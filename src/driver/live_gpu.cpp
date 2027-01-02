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

struct Module {
    Words annotations, types, code;
    u32 next = 1, fp = next++, ui = next++, boolean = next++, block = 0;
    UnorderedMap<StructDef*, u32> records;
    UnorderedMap<u32, u32> pointers;
    UnorderedMap<Var*, u32> locals;
    UnorderedSet<Func*> active;
    u32 glsl = 0, xy = 0, rgba = 0, image = 0, sampler = 0, sampled = 0;
    Var* result_slot = nullptr;
    u32 named_result = 0;

    u32 fragment_type(Type* t) {
        if (t->kind != T::Struct || !t->sd) return 0;
        auto* sd = t->sd;
        if (sd->is_union || !sd->bases.empty() || sd->polymorphic) return 0;
        if (sd->tmpl && sd->fields.empty() && sd->bindings.size() == 1 && !sd->bindings[0].second.ty) {
            StringView name = interner().name(sd->tmpl->name);
            if (name == "Texture2D") return image;
            if (name == "Sampler") return sampler;
        }
        StringView name = interner().name(sd->name);
        usize n = name == "float2" ? 2 : name == "float4" ? 4 : 0;
        if (!n || sd->fields.size() != n || t->size != n * 4) return 0;
        for (usize i = 0; i < n; ++i)
            if (sd->fields[i].ty->kind != T::Float || sd->fields[i].offset != 4 * i) return 0;
        return n == 2 ? xy : rgba;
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
            if (u32 v = fragment_type(t)) return v;
            fatal("GPU: unsupported fragment type {}", str(t));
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
        // The C++ ABI makes a record return into a hidden first parameter.
        // The other three parameters are references, already bound to SSA IDs.
        if (name == "gpu_sample" && a.size() == 4 && a[0]->kind == E::AddrOf && type(a[0]->a->ty) == rgba
            && a[1]->ty->is_ptr() && a[2]->ty->is_ptr() && a[3]->ty->is_ptr()
            && type(a[1]->ty->base) == image && type(a[2]->ty->base) == sampler && type(a[3]->ty->base) == xy) {
            Expr* coord = a[3]->kind == E::AddrOf ? a[3]->a : a[3];
            u32 tex = value(a[1]), filter = value(a[2]), uv = value(coord), pair = next++;
            put(code, OpSampledImage, {sampled, pair, tex, filter});
            put(code, OpImageSampleImplicitLod, {rgba, id, pair, uv});
            return id;
        }
        if (e->ty->kind == T::Float && std::all_of(a.begin(), a.end(), [](Expr* arg) { return arg->ty->kind == T::Float; })) {
            if (name == "gpu_pow" && a.size() == 2)
                put(code, OpExtInst, {fp, id, glsl, GLSLstd450Pow, value(a[0]), value(a[1])});
            else if (name == "gpu_clamp" && a.size() == 3)
                put(code, OpExtInst, {fp, id, glsl, GLSLstd450FClamp, value(a[0]), value(a[1]), value(a[2])});
            else if (name == "gpu_fwidth" && a.size() == 1)
                put(code, OpFwidth, {fp, id, value(a[0])});
            else if (name == "gpu_floor" && a.size() == 1)
                put(code, OpExtInst, {fp, id, glsl, GLSLstd450Floor, value(a[0])});
            else fatal(e->loc, "GPU: unsupported fragment intrinsic {}", name);
            return id;
        }
        fatal(e->loc, "GPU: unsupported fragment call {}", name);
    }

    u32 value(Expr* e) {
        u32 id = next++;
        switch (e->kind) {
            case E::Comma:
                // Materialization of a returned vector: (call(&tmp, ...), tmp).
                if (glsl && e->a->kind == E::Call && !e->a->cargs().empty() && e->b->kind == E::Var) {
                    Expr* dest = e->a->cargs()[0];
                    if (dest->kind == E::AddrOf && dest->a->kind == E::Var && dest->a->var == e->b->var
                        && e->b->var->prvalue) return value(e->a);
                }
                fatal(e->loc, "GPU: unsupported comma expression");
            case E::InitList: {
                const auto& args = e->cargs();
                if (!glsl || !std::all_of(args.begin(), args.end(), [](Expr* a) { return a->ty->kind == T::Float; }))
                    fatal(e->loc, "GPU: expected float vector components");
                if (type(e->ty) == xy && args.size() == 2)
                    put(code, OpCompositeConstruct, {xy, id, value(args[0]), value(args[1])});
                else if (type(e->ty) == rgba && args.size() == 4)
                    put(code, OpCompositeConstruct, {rgba, id, value(args[0]), value(args[1]), value(args[2]), value(args[3])});
                else fatal(e->loc, "GPU: initialize every vector component");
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
                    if (e->kind == E::Deref && e->a->kind == E::Var && fragment_type(e->ty)) return value(e->a);
                    u32 v = fragment_type(e->a->ty);
                    if (e->kind != E::Member || (v != xy && v != rgba)) fatal(e->loc, "GPU: expected vector component");
                    put(code, OpCompositeExtract, {fp, id, value(e->a), u32(e->ival / 4)});
                    return id;
                }
                u32 p = address(e);
                put(code, OpLoad, {type(e->ty), id, p, MemoryAccessAlignedMask, e->ty->align});
                return id;
            }
            case E::Cast:
                if (e->ty->kind == e->a->ty->kind && !e->ty->is_ptr()) return value(e->a);
                fatal(e->loc, "GPU: unsupported conversion from {} to {}", str(e->a->ty), str(e->ty));
            case E::Call: {
                Func* f = e->fn;
                if (glsl && f && !f->body) return intrinsic(e, id);
                if (!f || !f->body || e->cargs().size() != f->params.size() || active.contains(f))
                    fatal(e->loc, "GPU: expected a nonrecursive helper with a definition");
                Vec<u32> args;
                for (Expr* arg : e->cargs()) args.push_back(value(arg));
                active.insert(f);
                for (usize i = 0; i < args.size(); ++i) locals[f->params[i]] = args[i];
                u32 result = statement(f->body);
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
            case E::Add: case E::Sub: case E::Mul: case E::Div: case E::Lt: case E::Gt: {
                u32 a = value(e->a);
                if (e->kind == E::Add && e->ty->is_ptr()) {
                    put(code, OpPtrAccessChain, {type(e->ty), id, a, index(e->b, e->ty->base->size)});
                    return id;
                }
                bool floats = e->a->ty->kind == T::Float;
                if ((!floats && e->a->ty->kind != T::UInt) || e->a->ty->kind != e->b->ty->kind)
                    fatal(e->loc, "GPU: expected matching float or unsigned operands");
                Op op = e->kind == E::Lt ? (floats ? OpFOrdLessThan : OpULessThan)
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
                else if (!glsl || !init || init->kind != E::Comma || !fragment_type(s->var->ty))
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
                    fatal(e->loc, "GPU: fragment locals must be initialized once");
                }
                if (e->kind != E::Assign || (e->a->ty->kind != T::Float && e->a->ty->kind != T::UInt))
                    fatal(e->loc, "GPU: expected a scalar store");
                u32 v = value(e->b), p = address(e->a);
                put(code, OpStore, {p, v, MemoryAccessAlignedMask, e->a->ty->align});
                return 0;
            }
            case StmtKind::Return:
                if (s->expr) return value(s->expr);
                if (glsl && named_result && active.size() == 1) return named_result;
                fatal(s->loc, "GPU: early return");
            case StmtKind::Empty: return 0;
            default: fatal(s->loc, "GPU: unsupported statement {}", int(s->kind));
        }
    }

    void fragment(Func* entry, StringView name, const String& path) {
        Words out{MagicNumber, 0x00010000, 0, 0, 0};
        put(out, OpCapability, {CapabilityShader});
        put(out, OpExtInstImport, {glsl = next++, 0x4c534c47, 0x6474732e, 0x3035342e, 0}); // GLSL.std.450
        put(out, OpMemoryModel, {AddressingModelLogical, MemoryModelGLSL450});
        u32 fn = next++, input = next++, output = next++, v = next++, sig = next++;
        u32 words = u32(name.size() / 4 + 1);
        out.push_back(((5 + words) << 16) | OpEntryPoint);
        out.push_back(ExecutionModelFragment);
        out.push_back(fn);
        usize start = out.size();
        out.resize(start + words, 0);
        std::memcpy(out.data() + start, name.data(), name.size());
        out.push_back(input);
        out.push_back(output);
        put(out, OpExecutionMode, {fn, ExecutionModeOriginUpperLeft});
        put(types, OpTypeFloat, {fp, 32});
        put(types, OpTypeInt, {ui, 32, 0});
        put(types, OpTypeBool, {boolean});
        put(types, OpTypeVoid, {v});
        put(types, OpTypeFunction, {sig, v});
        put(types, OpTypeVector, {xy = next++, fp, 2});
        put(types, OpTypeVector, {rgba = next++, fp, 4});
        put(types, OpTypeImage, {image = next++, fp, Dim2D, 0, 0, 0, 1, ImageFormatUnknown});
        put(types, OpTypeSampler, {sampler = next++});
        put(types, OpTypeSampledImage, {sampled = next++, image});
        if (entry->params.size() < 2 || !entry->params[0]->ty->is_ptr() || fragment_type(entry->ty->base) != rgba
            || entry->params[1]->ty->kind != T::Ref || fragment_type(entry->params[1]->ty->base) != xy)
            fatal(entry->loc, "GPU: expected float4 fragment(float2, resources...)");
        result_slot = entry->params[0];
        auto global = [&](u32 id, u32 ty, u32 storage) {
            u32 ptr = next++;
            put(types, OpTypePointer, {ptr, storage, ty});
            put(types, OpVariable, {ptr, id, storage});
        };
        global(input, xy, StorageClassInput);
        global(output, rgba, StorageClassOutput);
        put(annotations, OpDecorate, {input, DecorationLocation, 0});
        put(annotations, OpDecorate, {output, DecorationLocation, 0});
        put(code, OpFunction, {v, fn, 0, sig});
        label(next++);
        UnorderedSet<u32> bindings;
        for (Var* p : entry->params) {
            if (p == result_slot) continue;
            if (p->ty->kind != T::Ref) fatal(entry->loc, "GPU: expected fragment record argument");
            u32 ty = type(p->ty->base), var = input;
            if (p != entry->params[1]) {
                if (ty != image && ty != sampler) fatal(entry->loc, "GPU: expected Texture2D<N> or Sampler<N>");
                i64 slot = p->ty->base->sd->bindings[0].second.value;
                if (slot < 0 || slot > UINT32_MAX || !bindings.insert(u32(slot)).second)
                    fatal(entry->loc, "GPU: invalid or duplicate binding {}", slot);
                global(var = next++, ty, StorageClassUniformConstant);
                put(annotations, OpDecorate, {var, DecorationDescriptorSet, 0});
                put(annotations, OpDecorate, {var, DecorationBinding, u32(slot)});
            }
            u32 loaded = next++;
            put(code, OpLoad, {ty, loaded, var});
            locals[p] = loaded;
        }
        active.insert(entry);
        u32 color = statement(entry->body);
        if (!color) fatal(entry->loc, "GPU: missing fragment result");
        put(code, OpStore, {output, color});
        finish(out, path);
    }

    void generate(Func* entry, const String& path) {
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
        finish(out, path);
    }

    void finish(Words& out, const String& path) {
        put(code, OpReturn, {});
        put(code, OpFunctionEnd, {});
        out[3] = next;
        for (auto* section : {&annotations, &types, &code})
            for (u32 word : *section) out.push_back(word);
        write_output_file(path.c_str(), {StringView(reinterpret_cast<const char*>(out.data()), out.size() * 4)}, false);
    }
};

void compile(const Vec<Func*>& functions, StringView name, const String& path, bool fragment = false) {
    Func* kernel = nullptr;
    for (auto* f : functions) if (f->body && interner().name(f->name) == name) {
        if (kernel) fatal(f->loc, "GPU: ambiguous entry {}", name);
        kernel = f;
    }
    if (!kernel) fatal("GPU: no function named {}", name);
    if (fragment) Module{}.fragment(kernel, name, path);
    else Module{}.generate(kernel, path);
}
}
