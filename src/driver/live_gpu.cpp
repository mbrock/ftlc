// MIT License, see LICENSE
// Read the checked C++ tree before the native
// lowerer discards element types, structure layouts and structured branches.
#include <spirv/unified1/spirv.hpp>
#include <spirv/unified1/GLSL.std.450.h>

namespace LiveGpu {
using namespace Ftl;
using namespace spv;
using E = ExprKind;
using T = TypeKind;
using Words = Vec<u32>;

void put(Words& w, Op op, std::initializer_list<u32> operands) {
    w.push_back((u32(operands.size() + 1) << 16) | u32(op));
    for (u32 n : operands) w.push_back(n);
}

void put(Words& w, Op op, std::initializer_list<u32> head, const Words& tail) {
    w.push_back((u32(head.size() + tail.size() + 1) << 16) | u32(op));
    for (u32 n : head) w.push_back(n);
    for (u32 n : tail) w.push_back(n);
}

struct Module {
    Words annotations, types, code;
    u32 next = 1, fp = next++, ui = next++, boolean = next++, block = 0;
    UnorderedMap<StructDef*, u32> records;
    UnorderedMap<u32, u32> pointers;
    UnorderedMap<Var*, u32> locals;
    UnorderedSet<Func*> active;
    u32 glsl = 0, xy = 0, xyz = 0, rgba = 0, image = 0, sampler = 0, sampled = 0;
    bool vertex = false;
    StructDef* vertex_record = nullptr;
    u32 vertex_type = 0;
    Words varyings;
    Var* result_slot = nullptr;
    u32 named_result = 0;

    u32 lanes(u32 ty) const {
        return ty == fp ? 1 : ty == xy ? 2 : ty == xyz ? 3 : ty == rgba ? 4 : 0;
    }

    u32 graphics_type(Type* t) {
        if (t->kind != T::Struct || !t->sd) return 0;
        auto* sd = t->sd;
        if (sd == vertex_record) return vertex_type;
        if (sd->is_union || !sd->bases.empty() || sd->polymorphic) return 0;
        if (sd->tmpl && sd->fields.empty() && sd->bindings.size() == 1 && !sd->bindings[0].second.ty) {
            StringView name = interner().name(sd->tmpl->name);
            if (name == "Texture2D") return image;
            if (name == "Sampler") return sampler;
        }
        StringView name = interner().name(sd->name);
        usize n = name == "float2" ? 2 : name == "float3" ? 3 : name == "float4" ? 4 : 0;
        if (!n || t->size != n * 4) return 0;
        // FTLC flattens anonymous unions. x and r share one lane.
        usize width = 0;
        for (const auto& f : sd->fields) {
            if (f.ty->kind != T::Float || f.bit_width) return 0;
            if (f.offset == 4 * width) ++width;
            else if (!f.in_union || f.offset + 4 != 4 * width) return 0;
        }
        if (width != n) return 0;
        return n == 2 ? xy : n == 3 ? xyz : rgba;
    }

    u32 pointer(u32 element, u32 stride) {
        if (auto it = pointers.find(element); it != pointers.end()) return it->second;
        u32 id = next++;
        put(types, OpTypePointer, {id, StorageClassPhysicalStorageBuffer, element});
        put(annotations, OpDecorate, {id, DecorationArrayStride, stride});
        return pointers[element] = id;
    }

    u32 type(Type* t) {
        if (t->kind == T::Float) return fp;
        if (t->kind == T::UInt) return ui;
        if (t->kind == T::Bool) return boolean;
        if (glsl) {
            if (u32 v = graphics_type(t)) return v;
            fatal("GPU: unsupported shader type {}", str(t));
        }
        if (t->kind == T::Ptr) return pointer(type(t->base), t->base->size);
        StructDef* sd = t->sd;
        if (t->kind != T::Struct || !sd || sd->is_union || !sd->bases.empty() || sd->polymorphic || sd->packed_layout)
            fatal("GPU: unsupported type {}", str(t));
        if (auto it = records.find(sd); it != records.end()) {
            if (!it->second) fatal("GPU: recursive record {}", str(t));
            return it->second;
        }
        records[sd] = 0;
        u32 id = next++;
        Words members;
        for (const auto& f : sd->fields) {
            if (f.ty->kind == T::Ptr && !(sd->tmpl && interner().name(sd->tmpl->name) == "Gpu"))
                fatal("GPU: raw pointer field '{}'; use Gpu<T>", interner().name(f.name));
            if (f.bit_width || f.offset % f.ty->align || f.ty->kind == T::Bool)
                fatal("GPU: unsupported layout of '{}'", interner().name(f.name));
            put(annotations, OpMemberDecorate, {id, u32(members.size()), DecorationOffset, f.offset});
            members.push_back(type(f.ty));
        }
        types.push_back((u32(members.size() + 2) << 16) | OpTypeStruct);
        types.push_back(id);
        for (u32 member : members) types.push_back(member);
        return records[sd] = id;
    }

    u32 constant(u32 ty, u32 bits) {
        u32 id = next++;
        put(types, OpConstant, {ty, id, bits});
        return id;
    }

    void label(u32 id) { put(code, OpLabel, {block = id}); }

    u32 address(Expr* e) {
        if (e->kind == E::Deref) return value(e->a);
        if (e->kind != E::Member || !e->a->ty->sd) fatal(e->loc, "GPU: expected a record field");
        auto& fields = e->a->ty->sd->fields;
        for (u32 i = 0; i < fields.size(); ++i) {
            if (fields[i].offset != e->ival) continue;
            u32 parent = address(e->a), id = next++;
            put(code, OpAccessChain, {pointer(type(e->ty), e->ty->size), id, parent, constant(ui, i)});
            return id;
        }
        fatal(e->loc, "GPU: unknown field offset");
    }

    // The C++ parser has already multiplied the index by sizeof(T). Keep
    // the element stride in the SPIR-V pointer type instead of adding bytes.
    u32 index(Expr* offset, u32 stride) {
        if (offset->kind == E::Int && offset->ival >= 0 && offset->ival % stride == 0 && offset->ival / stride <= UINT32_MAX)
            return constant(ui, u32(offset->ival / stride));
        if (offset->kind == E::Mul && offset->b->kind == E::Int && offset->b->ival == stride) {
            Expr* i = offset->a;
            if (i->kind == E::Cast && i->a->ty->kind == T::UInt) return value(i->a);
        }
        fatal(offset->loc, "GPU: expected an unsigned element index");
    }

    u32 intrinsic(Expr* e, u32 id) {
        StringView name = interner().name(e->fn->inst_of ? e->fn->inst_of->name : e->fn->name);
        const auto& a = e->cargs();
        u32 ret = type(e->fn->ty->base);
        usize first = lanes(ret) > 1 ? 1 : 0; // hidden C++ result slot
        if (!lanes(ret) || a.size() <= first || (first && a[0]->kind != E::AddrOf))
            fatal(e->loc, "GPU: bad intrinsic signature for {}", name);
        usize n = a.size() - first;
        auto arg_type = [&](usize i) {
            Type* t = a[first + i]->ty;
            return type(t->is_ptr() ? t->base : t);
        };
        auto arg = [&](usize i) { return value(a[first + i]); };
        u32 left = arg_type(0);
        if (name == "gpu_sample" && n == 3 && ret == rgba && left == image
            && arg_type(1) == sampler && arg_type(2) == xy) {
            if (vertex) fatal(e->loc, "GPU: implicit LOD sampling requires a fragment shader");
            u32 tex = arg(0), filter = arg(1), uv = arg(2), pair = next++;
            put(code, OpSampledImage, {sampled, pair, tex, filter});
            put(code, OpImageSampleImplicitLod, {rgba, id, pair, uv});
        } else if (name == "rgba" && n == 2 && left == xyz && ret == rgba && arg_type(1) == fp) {
            put(code, OpCompositeConstruct, {ret, id, arg(0), arg(1)});
        } else if (name == "rgb" && n == 1 && left == rgba && ret == xyz) {
            u32 src = arg(0);
            put(code, OpVectorShuffle, {ret, id, src, src, 0, 1, 2});
        } else if (name == "swizzle" && lanes(left) > 1 && first && n == lanes(ret) + 1) {
            Words indices;
            for (usize i = 1; i < n; ++i) {
                Expr* k = a[first + i];
                if (k->kind != E::Int || k->ival < 0 || k->ival >= lanes(left))
                    fatal(k->loc, "GPU: swizzle needs a constant lane in [0, {})", lanes(left));
                indices.push_back(u32(k->ival));
            }
            u32 src = arg(0);
            put(code, OpVectorShuffle, {ret, id, src, src}, indices);
        } else if (name == "dot" && n == 2 && ret == fp && lanes(left) > 1 && left == arg_type(1)) {
            put(code, OpDot, {fp, id, arg(0), arg(1)});
        } else if (name == "length" && n == 1 && ret == fp && lanes(left) > 1) {
            put(code, OpExtInst, {fp, id, glsl, GLSLstd450Length, arg(0)});
        } else if (name == "gpu_fwidth" && n == 1 && ret == left) {
            if (vertex) fatal(e->loc, "GPU: derivatives require a fragment shader");
            put(code, OpFwidth, {ret, id, arg(0)});
        } else if (name == "operator-" && n == 1 && first && left == ret) {
            put(code, OpFNegate, {ret, id, arg(0)});
        } else {
            // Broadcast each scalar once. Preserve operand order for s-v and s/v.
            Words args;
            for (usize i = 0; i < n; ++i) {
                u32 ty = arg_type(i), v = arg(i);
                if (ty == fp && first) {
                    u32 splat = next++;
                    put(code, OpCompositeConstruct, {ret, splat}, Words(lanes(ret), v));
                    v = splat;
                } else if (ty != ret) fatal(e->loc, "GPU: incompatible arguments to {}", name);
                args.push_back(v);
            }
            Op op = name == "operator+" ? OpFAdd : name == "operator-" ? OpFSub
                  : name == "operator*" ? OpFMul : name == "operator/" ? OpFDiv : OpNop;
            if (op != OpNop && first && n == 2) {
                put(code, op, {ret, id}, args);
                put(annotations, OpDecorate, {id, DecorationNoContraction});
            } else {
                u32 ext = name == "gpu_pow" && n == 2 ? GLSLstd450Pow
                    : name == "gpu_clamp" && n == 3 ? GLSLstd450FClamp
                    : name == "gpu_floor" && n == 1 ? GLSLstd450Floor
                    : name == "normalize" && first && n == 1 ? GLSLstd450Normalize
                    : name == "cross" && ret == xyz && n == 2 ? GLSLstd450Cross
                    : name == "mix" && n == 3 ? GLSLstd450FMix : 0;
                if (!ext) fatal(e->loc, "GPU: unsupported shader intrinsic {}", name);
                put(code, OpExtInst, {ret, id, glsl, ext}, args);
            }
        }
        return id;
    }

    u32 value(Expr* e) {
        u32 id = next++;
        switch (e->kind) {
            case E::AddrOf:
                if (glsl && graphics_type(e->a->ty)) return value(e->a);
                fatal(e->loc, "GPU: unsupported address");
            case E::Comma: {
                // Materialized records end in tmp or &tmp. The producer
                // must initialize that very temporary, never a user local.
                Expr* tmp = e->b->kind == E::AddrOf ? e->b->a : e->b;
                if (!glsl || tmp->kind != E::Var || !(tmp->var->prvalue || tmp->var->is_temp))
                    fatal(e->loc, "GPU: expected a temporary");
                if (e->a->kind == E::Assign && e->a->a->kind == E::Var && e->a->a->var == tmp->var)
                    return value(e->a->b);
                if (e->a->kind == E::Call && !e->a->cargs().empty()) {
                    Expr* dest = e->a->cargs()[0];
                    if (dest->kind == E::AddrOf && dest->a->kind == E::Var && dest->a->var == tmp->var)
                        return value(e->a);
                }
                fatal(e->loc, "GPU: unsupported comma expression");
            }
            case E::InitList: {
                const auto& args = e->cargs();
                u32 ty = graphics_type(e->ty);
                if (!glsl || !ty || (ty != vertex_type && lanes(ty) < 2))
                    fatal(e->loc, "GPU: expected a vector or vertex result");
                Words parts;
                for (auto* arg : args) {
                    // A void initializer marks an unused alias in the union.
                    if (arg->kind == E::InitList && arg->ty->kind == T::Void) continue;
                    parts.push_back(value(arg));
                }
                if (parts.size() != (ty == vertex_type ? e->ty->sd->fields.size() : lanes(ty)))
                    fatal(e->loc, "GPU: initialize every component of the vector or vertex result");
                put(code, OpCompositeConstruct, {ty, id}, parts);
                return id;
            }
            case E::Float:
                if (e->ty->kind != T::Float) fatal(e->loc, "GPU: use a float literal");
                return constant(fp, std::bit_cast<u32>(float(e->fval)));
            case E::Int:
                if (e->ty->kind != T::UInt) fatal(e->loc, "GPU: use an unsigned literal");
                return constant(ui, u32(e->ival));
            case E::Var:
                if (auto it = locals.find(e->var); it != locals.end()) return it->second;
                fatal(e->loc, "GPU: unknown local or host global");
            case E::Member: case E::Deref: {
                if (glsl) {
                    if (e->kind == E::Deref && e->a->kind == E::Var && graphics_type(e->ty)) return value(e->a);
                    if (e->kind != E::Member || lanes(graphics_type(e->a->ty)) < 2)
                        fatal(e->loc, "GPU: expected vector component");
                    put(code, OpCompositeExtract, {fp, id, value(e->a), u32(e->ival / 4)});
                    return id;
                }
                u32 p = address(e);
                put(code, OpLoad, {type(e->ty), id, p, MemoryAccessAlignedMask, e->ty->align});
                return id;
            }
            case E::Cast:
                if (e->ty->kind == T::Float && e->a->ty->kind == T::UInt) {
                    put(code, OpConvertUToF, {fp, id, value(e->a)});
                    return id;
                }
                if (e->ty->kind == e->a->ty->kind && !e->ty->is_ptr()) return value(e->a);
                fatal(e->loc, "GPU: unsupported conversion from {} to {}", str(e->a->ty), str(e->ty));
            case E::Call: {
                Func* f = e->fn;
                if (glsl && f && !f->body) return intrinsic(e, id);
                if (!f || !f->body || e->cargs().size() != f->params.size() || active.contains(f))
                    fatal(e->loc, "GPU: expected a nonrecursive helper with a definition");
                usize first = glsl && graphics_type(f->ty->base) ? 1 : 0;
                if (first && f->params.empty()) fatal(e->loc, "GPU: missing return slot");
                Words args;
                for (usize i = first; i < f->params.size(); ++i) args.push_back(value(e->cargs()[i]));
                active.insert(f);
                for (usize i = 0; i < args.size(); ++i) locals[f->params[first + i]] = args[i];
                Var* saved_slot = result_slot;
                u32 saved_result = named_result;
                result_slot = first ? f->params[0] : nullptr;
                named_result = 0;
                u32 result = statement(f->body);
                result_slot = saved_slot;
                named_result = saved_result;
                active.erase(f);
                if (!result) fatal(e->loc, "GPU: helper must end with a value");
                return result;
            }
            case E::Cond: {
                u32 test = value(e->a), yes = next++, no = next++, end = next++;
                put(code, OpSelectionMerge, {end, 0});
                put(code, OpBranchConditional, {test, yes, no});
                label(yes);
                u32 a = value(e->b), left = block;
                put(code, OpBranch, {end});
                label(no);
                u32 b = value(e->c), right = block;
                put(code, OpBranch, {end});
                label(end);
                put(code, OpPhi, {type(e->ty), id, a, left, b, right});
                return id;
            }
            case E::Neg:
                if (e->ty->kind != T::Float) fatal(e->loc, "GPU: expected float negation");
                put(code, OpFNegate, {fp, id, value(e->a)});
                return id;
            case E::Add: case E::Sub: case E::Mul: case E::Div: case E::Lt: case E::Gt: case E::Eq: case E::Ne: {
                u32 a = value(e->a);
                if (e->kind == E::Add && e->ty->is_ptr()) {
                    put(code, OpPtrAccessChain, {type(e->ty), id, a, index(e->b, e->ty->base->size)});
                    return id;
                }
                bool floats = e->a->ty->kind == T::Float;
                if ((!floats && e->a->ty->kind != T::UInt) || e->a->ty->kind != e->b->ty->kind)
                    fatal(e->loc, "GPU: expected matching float or unsigned operands");
                Op op = e->kind == E::Eq ? (floats ? OpFOrdEqual : OpIEqual)
                    : e->kind == E::Ne ? (floats ? OpFUnordNotEqual : OpINotEqual)
                    : e->kind == E::Lt ? (floats ? OpFOrdLessThan : OpULessThan)
                    : e->kind == E::Gt ? (floats ? OpFOrdGreaterThan : OpUGreaterThan)
                    : e->kind == E::Add ? (floats ? OpFAdd : OpIAdd)
                    : e->kind == E::Sub ? (floats ? OpFSub : OpISub)
                    : e->kind == E::Mul ? (floats ? OpFMul : OpIMul) : (floats ? OpFDiv : OpUDiv);
                put(code, op, {type(e->ty), id, a, value(e->b)});
                if (e->ty->kind == T::Float) put(annotations, OpDecorate, {id, DecorationNoContraction});
                return id;
            }
            default: fatal(e->loc, "GPU: unsupported expression {}", int(e->kind));
        }
    }

    u32 statement(Stmt* s) {
        switch (s->kind) {
            case StmtKind::Block:
                for (auto* item : s->clist()) if (u32 v = statement(item)) return v;
                return 0;
            case StmtKind::Decl: {
                Expr* init = s->expr;
                if (init && init->kind == E::Assign && init->a->kind == E::Var && init->a->var == s->var)
                    init = init->b;
                else if (!glsl || !init || init->kind != E::Comma || !graphics_type(s->var->ty))
                    fatal(s->loc, "GPU: initialize locals at declaration");
                locals[s->var] = value(init);
                // Named return value optimization eliminates the final copy.
                if (glsl && s->var->in_return_slot) named_result = locals[s->var];
                return 0;
            }
            case StmtKind::If: {
                if (s->els) fatal(s->loc, "GPU: use a conditional expression for two alternatives");
                u32 test = value(s->expr), yes = next++, end = next++;
                put(code, OpSelectionMerge, {end, 0});
                put(code, OpBranchConditional, {test, yes, end});
                label(yes);
                if (statement(s->body)) fatal(s->loc, "GPU: conditional return");
                put(code, OpBranch, {end});
                label(end);
                return 0;
            }
            case StmtKind::Expr: {
                Expr* e = s->expr;
                if (glsl) {
                    if (e->kind == E::Cast && e->ty->kind == T::Void) e = e->a;
                    if (e->kind == E::Comma && e->b->kind == E::Var && e->b->var->in_return_slot)
                        return value(e);
                    if (e->kind == E::Assign && e->a->kind == E::Deref && e->a->a->kind == E::Var
                        && e->a->a->var == result_slot) return value(e->b);
                    fatal(e->loc, "GPU: shader locals must be initialized once");
                }
                if (e->kind != E::Assign || (e->a->ty->kind != T::Float && e->a->ty->kind != T::UInt))
                    fatal(e->loc, "GPU: expected a scalar store");
                u32 v = value(e->b), p = address(e->a);
                put(code, OpStore, {p, v, MemoryAccessAlignedMask, e->a->ty->align});
                return 0;
            }
            case StmtKind::Return:
                if (s->expr) return value(s->expr);
                if (glsl && named_result) return named_result;
                fatal(s->loc, "GPU: early return");
            case StmtKind::Empty: return 0;
            default: fatal(s->loc, "GPU: unsupported statement {}", int(s->kind));
        }
    }

    Words graphics(Func* entry, StringView name, bool is_vertex) {
        vertex = is_vertex;
        Words out{MagicNumber, 0x00010000, 0, 0, 0};
        put(out, OpCapability, {CapabilityShader});
        put(out, OpExtInstImport, {glsl = next++, 0x4c534c47, 0x6474732e, 0x3035342e, 0}); // GLSL.std.450
        put(out, OpMemoryModel, {AddressingModelLogical, MemoryModelGLSL450});
        u32 fn = next++, v = next++, sig = next++;
        Words interface(name.size() / 4 + 1, 0);
        std::memcpy(interface.data(), name.data(), name.size());
        put(types, OpTypeFloat, {fp, 32});
        put(types, OpTypeInt, {ui, 32, 0});
        put(types, OpTypeBool, {boolean});
        put(types, OpTypeVoid, {v});
        put(types, OpTypeFunction, {sig, v});
        put(types, OpTypeVector, {xy = next++, fp, 2});
        put(types, OpTypeVector, {xyz = next++, fp, 3});
        put(types, OpTypeVector, {rgba = next++, fp, 4});
        put(types, OpTypeImage, {image = next++, fp, Dim2D, 0, 0, 0, 1, ImageFormatUnknown});
        put(types, OpTypeSampler, {sampler = next++});
        put(types, OpTypeSampledImage, {sampled = next++, image});
        Type* ret = entry->ty->base;
        if (entry->params.empty() || !entry->params[0]->ty->is_ptr() || ret->kind != T::Struct || !ret->sd)
            fatal(entry->loc, "GPU: expected a float4 or vertex record result");
        result_slot = entry->params[0];
        auto global = [&](u32 ty, u32 storage, u32 decoration, u32 location) {
            u32 ptr = next++, id = next++;
            put(types, OpTypePointer, {ptr, storage, ty});
            put(types, OpVariable, {ptr, id, storage});
            put(annotations, OpDecorate, {id, decoration, location});
            if (storage != StorageClassUniformConstant) interface.push_back(id);
            return id;
        };
        // A bare float4 writes position or color. Vertex records put clip
        // position first and interpolate the other fields in declaration order.
        Words outputs, members;
        if (graphics_type(ret) != rgba) {
            auto* sd = ret->sd;
            if (!vertex || sd->is_union || !sd->bases.empty() || sd->polymorphic || sd->fields.empty()
                || graphics_type(sd->fields[0].ty) != rgba)
                fatal(entry->loc, "GPU: expected float4 or a vertex record starting with float4 position");
            for (const auto& field : sd->fields) {
                u32 ty = type(field.ty);
                if (!lanes(ty) || field.bit_width) fatal(entry->loc, "GPU: expected floating-point varying");
                members.push_back(ty);
            }
            vertex_record = sd;
            put(types, OpTypeStruct, {vertex_type = next++}, members);
        }
        if (vertex) {
            outputs.push_back(global(rgba, StorageClassOutput, DecorationBuiltIn, BuiltInPosition));
            for (u32 i = 1; i < members.size(); ++i) {
                outputs.push_back(global(members[i], StorageClassOutput, DecorationLocation, i - 1));
                varyings.push_back(lanes(members[i]));
            }
        } else outputs.push_back(global(rgba, StorageClassOutput, DecorationLocation, 0));
        put(code, OpFunction, {v, fn, 0, sig});
        label(next++);
        UnorderedSet<u32> bindings;
        u32 location = 0;
        for (Var* p : entry->params) {
            if (p == result_slot) continue;
            Type* t = p->ty->kind == T::Ref ? p->ty->base : p->ty;
            u32 ty = type(t), var;
            if (vertex && p == entry->params[1] && ty == ui) {
                var = global(ui, StorageClassInput, DecorationBuiltIn, BuiltInVertexIndex);
            } else if (lanes(ty)) {
                var = global(ty, StorageClassInput, DecorationLocation, location++);
                if (!vertex) varyings.push_back(lanes(ty));
            } else if (!vertex && (ty == image || ty == sampler)) {
                i64 slot = t->sd->bindings[0].second.value;
                if (slot < 0 || slot > UINT32_MAX || !bindings.insert(u32(slot)).second)
                    fatal(entry->loc, "GPU: invalid or duplicate binding {}", slot);
                var = global(ty, StorageClassUniformConstant, DecorationBinding, u32(slot));
                put(annotations, OpDecorate, {var, DecorationDescriptorSet, 0});
            } else fatal(entry->loc, "GPU: unsupported stage input {}", str(t));
            u32 loaded = next++;
            put(code, OpLoad, {ty, loaded, var});
            locals[p] = loaded;
        }
        put(out, OpEntryPoint, {u32(vertex ? ExecutionModelVertex : ExecutionModelFragment), fn}, interface);
        if (!vertex) put(out, OpExecutionMode, {fn, ExecutionModeOriginUpperLeft});
        active.insert(entry);
        u32 result = statement(entry->body);
        if (!result) fatal(entry->loc, "GPU: missing shader result");
        for (u32 i = 0; i < outputs.size(); ++i) {
            u32 part = result;
            if (vertex_record) put(code, OpCompositeExtract, {members[i], part = next++, result, i});
            put(code, OpStore, {outputs[i], part});
        }
        finish(out);
        return out;
    }

    Words compute(Func* entry) {
        if (entry->params.size() != 2 || !entry->params[0]->ty->is_ptr() || !entry->params[0]->ty->base->is_struct()
            || entry->params[1]->ty->kind != T::UInt || entry->ty->base->kind != T::Void)
            fatal(entry->loc, "GPU: expected void kernel(Record*, unsigned)");
        Words out{MagicNumber, 0x00010500, 0, 0, 0};
        u32 fn = next++, gid = next++, args = next++, v = next++, sig = next++;
        put(out, OpCapability, {CapabilityShader});
        put(out, OpCapability, {CapabilityPhysicalStorageBufferAddresses});
        put(out, OpMemoryModel, {AddressingModelPhysicalStorageBuffer64, MemoryModelGLSL450});
        put(out, OpEntryPoint, {ExecutionModelGLCompute, fn, 0x6e69616d, 0, gid, args}); // "main"
        put(out, OpExecutionMode, {fn, ExecutionModeLocalSize, 64, 1, 1});
        put(annotations, OpDecorate, {gid, DecorationBuiltIn, BuiltInGlobalInvocationId});
        put(types, OpTypeFloat, {fp, 32});
        put(types, OpTypeInt, {ui, 32, 0});
        put(types, OpTypeBool, {boolean});
        put(types, OpTypeVoid, {v});
        put(types, OpTypeFunction, {sig, v});
        u32 vec = next++, input = next++, root = type(entry->params[0]->ty);
        u32 push = next++, pushPtr = next++, argPtr = next++;
        put(types, OpTypeVector, {vec, ui, 3});
        put(types, OpTypePointer, {input, StorageClassInput, vec});
        put(types, OpTypeStruct, {push, root});
        put(annotations, OpDecorate, {push, DecorationBlock});
        put(annotations, OpMemberDecorate, {push, 0, DecorationOffset, 0});
        put(types, OpTypePointer, {pushPtr, StorageClassPushConstant, push});
        put(types, OpTypePointer, {argPtr, StorageClassPushConstant, root});
        put(code, OpVariable, {input, gid, StorageClassInput});
        put(code, OpVariable, {pushPtr, args, StorageClassPushConstant});
        put(code, OpFunction, {v, fn, 0, sig});
        label(next++);
        u32 xyz = next++, x = next++, slot = next++, base = next++;
        put(code, OpLoad, {vec, xyz, gid});
        put(code, OpCompositeExtract, {ui, x, xyz, 0});
        put(code, OpAccessChain, {argPtr, slot, args, constant(ui, 0)});
        put(code, OpLoad, {root, base, slot});
        locals[entry->params[0]] = base;
        locals[entry->params[1]] = x;
        active.insert(entry);
        statement(entry->body);
        finish(out);
        return out;
    }

    void finish(Words& out) {
        put(code, OpReturn, {});
        put(code, OpFunctionEnd, {});
        out[3] = next;
        for (auto* section : {&annotations, &types, &code})
            for (u32 word : *section) out.push_back(word);
    }
};

Func* find_entry(const Vec<Func*>& functions, StringView name) {
    Func* kernel = nullptr;
    for (auto* f : functions) if (f->body && interner().name(f->name) == name) {
        if (kernel) fatal(f->loc, "GPU: ambiguous entry {}", name);
        kernel = f;
    }
    if (!kernel) fatal("GPU: no function named {}", name);
    return kernel;
}

void write_module(const String& path, const Words& out) {
    write_output_file(path.c_str(), {StringView(reinterpret_cast<const char*>(out.data()), out.size() * 4)}, false);
}

void graphics(const Vec<Func*>& functions, const Options& opt) {
    Module vs, fs;
    Words vert, frag;
    if (!opt.vertex.empty()) vert = vs.graphics(find_entry(functions, opt.vertex), opt.vertex, true);
    if (!opt.fragment.empty()) frag = fs.graphics(find_entry(functions, opt.fragment), opt.fragment, false);
    if (vert.empty() || frag.empty()) write_module(opt.output, vert.empty() ? frag : vert);
    else {
        if (vs.varyings != fs.varyings) fatal("GPU: vertex outputs and fragment inputs must match by location and width");
        write_module(opt.output + ".vertex.spv", vert);
        write_module(opt.output + ".fragment.spv", frag);
    }
}
}
