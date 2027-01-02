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
    UnorderedMap<u32, u32> storage_pointers;
    UnorderedMap<Var*, u32> locals;
    UnorderedSet<Func*> active;
    u32 glsl = 0, xy = 0, xyz = 0, rgba = 0, image = 0, sampler = 0, sampled = 0;
    u32 texel_xy = 0, depth = 0, sampled_depth = 0, mip_zero = 0;
    u32 mat4 = 0, uint4 = 0;
    UnorderedMap<Var*, u32> uniforms;
    UnorderedMap<u32, u32> uniform_pointers;
    UnorderedMap<u32, Words> bindings;
    ExecutionModel stage = ExecutionModelMax;
    bool contract = false;
    Var* invocation = nullptr;
    u32 global_id = 0, local_index = 0;
    StructDef* output_record = nullptr;
    UnorderedMap<StructDef*, u32> wrappers;
    u32 output_type = 0;
    Words varyings;
    Var* result_slot = nullptr;
    Var* named_result = nullptr;
    Words variables;
    UnorderedMap<u32, u32> function_pointers;
    UnorderedMap<Var*, u32> slots;

    u32 lanes(u32 ty) const {
        return ty == fp ? 1 : ty == xy ? 2 : ty == xyz ? 3 : ty == rgba ? 4 : 0;
    }

    // Interface tags disappear after decorating the stage variable. Inside
    // the shader the only field is the value itself, including scalar tags.
    bool flat(Type* t) {
        if (!t->is_struct() || !t->sd || !t->sd->tmpl || interner().name(t->sd->tmpl->name) != "Flat") return false;
        auto* sd = t->sd;
        if (sd->is_union || !sd->bases.empty() || sd->polymorphic || sd->bindings.size() != 1
            || sd->fields.size() != 1 || interner().name(sd->fields[0].name) != "value"
            || !sd->bindings[0].second.ty || sd->fields[0].ty != sd->bindings[0].second.ty)
            fatal("GPU: expected Flat<T> with one value field");
        u32 ty = type(sd->fields[0].ty);
        if (!lanes(ty)) fatal("GPU: flat varying must be a float or float vector");
        wrappers[sd] = ty;
        return true;
    }

    u32 graphics_type(Type* t) {
        if (t->kind != T::Struct || !t->sd) return 0;
        auto* sd = t->sd;
        if (sd == output_record) return output_type;
        if (auto it = wrappers.find(sd); it != wrappers.end()) return it->second;
        if (sd->is_union || !sd->bases.empty() || sd->polymorphic) return 0;
        if (sd->tmpl && sd->fields.empty() && sd->bindings.size() == 1 && !sd->bindings[0].second.ty) {
            StringView name = interner().name(sd->tmpl->name);
            if (name == "Texture2D") return image;
            if (name == "Depth2D") return depth;
            if (name == "Sampler") return sampler;
        }
        StringView name = interner().name(sd->name);
        if (name == "uint4") {
            if (t->size != 16 || sd->fields.size() != 4 || sd->packed_layout) return 0;
            for (u32 i = 0; i < 4; ++i) {
                const auto& f = sd->fields[i];
                if (f.ty->kind != T::UInt || f.offset != i * 4 || f.bit_width || f.in_union) return 0;
            }
            return uint4;
        }
        if (name == "float4x4") {
            if (!mat4 || t->size != 64 || sd->packed_layout || sd->fields.size() != 4) return 0;
            for (u32 i = 0; i < 4; ++i) {
                const auto& f = sd->fields[i];
                if (f.offset != 16 * i || f.in_union || f.bit_width || f.packed_align
                    || f.ty->size != 16 || graphics_type(f.ty) != rgba || f.ty->sd->packed_layout) return 0;
            }
            return mat4;
        }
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

    // A helper's private record is a composite. Unlike a uniform or
    // storage block it has no byte layout, descriptor or stage locations.
    u32 local_type(Type* t) {
        if (u32 ty = graphics_type(t)) return ty;
        if (!t->is_struct() || !t->sd) return 0;
        auto* sd = t->sd;
        if (sd->tmpl || sd->is_union || sd->packed_layout || !sd->bases.empty() || sd->polymorphic
            || sd->fields.empty() || !sd->unnamed_bits.empty() || sd->fields.size() > UINT16_MAX - 2) return 0;
        if (auto it = records.find(sd); it != records.end()) return it->second;
        Words fields;
        for (const auto& field : sd->fields) {
            u32 ty = type(field.ty);
            if (field.in_union || field.bit_width || (!lanes(ty) && ty != boolean && ty != ui && ty != mat4 && ty != uint4))
                fatal("GPU: expected a scalar, vector or matrix in '{}'", interner().name(field.name));
            fields.push_back(ty);
        }
        u32 id = next++;
        put(types, OpTypeStruct, {id}, fields);
        return records[sd] = id;
    }

    bool uniform(Type* t) {
        return t->is_struct() && t->sd && t->sd->tmpl && interner().name(t->sd->tmpl->name) == "Uniform";
    }

    u32 uniform_block(Type* t, Words& layout) {
        auto* wrapper = t->sd;
        Type* record = wrapper->bindings[0].second.ty;
        if (!record || !record->is_struct() || !record->sd || wrapper->is_union || wrapper->packed_layout
            || !wrapper->bases.empty() || wrapper->polymorphic || wrapper->fields.size() != 1
            || interner().name(wrapper->fields[0].name) != "value" || wrapper->fields[0].offset
            || wrapper->fields[0].in_union || wrapper->fields[0].ty->sd != record->sd || t->size != record->size)
            fatal("GPU: expected Uniform<T, Binding> with a single record value");
        auto* sd = record->sd;
        if (sd->is_union || !sd->bases.empty() || sd->polymorphic || sd->packed_layout || sd->fields.empty()
            || !sd->unnamed_bits.empty() || sd->fields.size() > UINT16_MAX - 2) // OpTypeStruct word count
            fatal("GPU: unsupported uniform record {}", str(record));
        u32 id = next++, offset = 0;
        Words members;
        // Both supported std140 types have base alignment 16 and no tail padding.
        for (const auto& f : sd->fields) {
            u32 ty = graphics_type(f.ty), index = u32(members.size());
            if ((ty != rgba && ty != mat4) || f.bit_width || f.in_union || f.packed_align
                || f.ty->sd->packed_layout || f.offset != offset)
                fatal("GPU: expected contiguous std140 float4 or float4x4 at '{}'", interner().name(f.name));
            put(annotations, OpMemberDecorate, {id, index, DecorationOffset, offset});
            if (ty == mat4) {
                put(annotations, OpMemberDecorate, {id, index, DecorationColMajor});
                put(annotations, OpMemberDecorate, {id, index, DecorationMatrixStride, 16});
            }
            members.push_back(ty);
            layout.push_back(f.ty->size);
            offset += f.ty->size;
        }
        if (record->size != offset) fatal("GPU: unexpected uniform size for {}", str(record));
        put(types, OpTypeStruct, {id}, members);
        put(annotations, OpDecorate, {id, DecorationBlock});
        return id;
    }

    // u.value is the block itself. Load only the selected field, not the whole frame.
    bool load_uniform_field(Expr* e, u32 id) {
        if (e->a->kind != E::Member) return false;
        Expr* root = e->a->a;
        if (root->kind == E::Deref) root = root->a;
        if (root->kind != E::Var) return false;
        auto it = uniforms.find(root->var);
        if (it == uniforms.end()) return false;
        const auto& fields = e->a->ty->sd->fields;
        for (u32 i = 0; i < fields.size(); ++i) {
            if (fields[i].offset != e->ival) continue;
            u32 ty = type(fields[i].ty), addr = next++;
            u32& ptr = uniform_pointers[ty];
            if (!ptr) put(types, OpTypePointer, {ptr = next++, StorageClassUniform, ty});
            put(code, OpAccessChain, {ptr, addr, it->second, constant(ui, i)});
            put(code, OpLoad, {ty, id, addr});
            return true;
        }
        fatal(e->loc, "GPU: unknown uniform field offset");
    }

    Type* storage_element(Type* t) {
        auto* sd = t->sd;
        if (t->kind != T::Struct || !sd || !sd->tmpl) return nullptr;
        StringView name = interner().name(sd->tmpl->name);
        if (name != "Storage" && name != "RWStorage" && name != "Shared") return nullptr;
        if (sd->is_union || !sd->fields.empty() || !sd->bases.empty() || sd->polymorphic || sd->packed_layout
            || sd->bindings.size() != 2 || !sd->bindings[0].second.ty || sd->bindings[1].second.ty)
            fatal("GPU: expected Storage<T, Binding>");
        return sd->bindings[0].second.ty;
    }

    u32 storage_buffer(Type* element, u32 binding, bool writable, bool shared) {
        u32 ty = type(element);
        // The C++ float3 stride is 12, not the 16 required for a std430 array.
        u32 stride = ty == ui || ty == fp ? 4 : ty == xy ? 8 : ty == rgba || ty == uint4 ? 16 : 0;
        if (!stride || element->size != stride || (element->sd && element->sd->packed_layout))
            fatal("GPU: unsupported storage element layout {}", str(element));
        u32 array = next++, record = next++, ptr = next++, var = next++, item = next++;
        if (shared) {
            if (!binding) fatal("GPU: empty shared array");
            put(types, OpTypeArray, {array, ty, constant(ui, binding)});
            put(types, OpTypePointer, {ptr, StorageClassWorkgroup, array});
            put(types, OpTypePointer, {item, StorageClassWorkgroup, ty});
            put(types, OpVariable, {ptr, var, StorageClassWorkgroup});
            storage_pointers[var] = item;
            return var;
        }
        put(types, OpTypeRuntimeArray, {array, ty});
        put(annotations, OpDecorate, {array, DecorationArrayStride, element->size});
        put(types, OpTypeStruct, {record, array});
        put(annotations, OpDecorate, {record, DecorationBlock});
        put(annotations, OpMemberDecorate, {record, 0, DecorationOffset, 0});
        if (!writable) put(annotations, OpMemberDecorate, {record, 0, DecorationNonWritable});
        put(types, OpTypePointer, {ptr, StorageClassStorageBuffer, record});
        put(types, OpTypePointer, {item, StorageClassStorageBuffer, ty});
        put(types, OpVariable, {ptr, var, StorageClassStorageBuffer});
        put(annotations, OpDecorate, {var, DecorationDescriptorSet, 0});
        put(annotations, OpDecorate, {var, DecorationBinding, binding});
        storage_pointers[var] = item;
        return var;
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
        u32 ret = e->fn->ty->base->kind == T::Void ? 0 : type(e->fn->ty->base);
        usize first = lanes(ret) > 1 || ret == mat4 || ret == uint4 ? 1 : 0; // hidden C++ result slot
        if (name == "gpu_discard_if") {
            if (stage != ExecutionModelFragment || ret || a.size() != 1 || a[0]->ty->kind != T::Bool)
                fatal(e->loc, "GPU: gpu_discard_if needs a fragment condition");
            u32 test = value(a[0]), kill = next++, end = next++;
            put(code, OpSelectionMerge, {end, 0});
            put(code, OpBranchConditional, {test, kill, end});
            label(kill);
            put(code, OpKill, {});
            label(end);
            return 0;
        }
        if (name == "gpu_barrier" && stage == ExecutionModelGLCompute && !ret && a.empty()) {
            u32 scope = constant(ui, ScopeWorkgroup);
            put(code, OpControlBarrier, {scope, scope, constant(ui, MemorySemanticsAcquireReleaseMask | MemorySemanticsWorkgroupMemoryMask)});
            return 0;
        }
        if (name == "gpu_load" || name == "gpu_store" || name == "gpu_atomic_add") {
            bool load = name == "gpu_load", atomic = name == "gpu_atomic_add";
            if (a.size() != first + (load ? 2 : 3) || (first && a[0]->kind != E::AddrOf) || a[first + 1]->ty->kind != T::UInt)
                fatal(e->loc, "GPU: invalid buffer operation {}", name);
            Type* t = a[first]->ty;
            if (t->is_ptr()) t = t->base;
            Type* element = storage_element(t);
            if (!element) fatal(e->loc, "GPU: expected a buffer");
            StringView kind = interner().name(t->sd->tmpl->name);
            u32 ty = type(element);
            if ((load && ret != ty) || (!load && (kind == "Storage" || stage != ExecutionModelGLCompute))
                || (atomic && (kind != "RWStorage" || ty != ui || ret != ui)) || (!load && !atomic && ret))
                fatal(e->loc, "GPU: incompatible buffer for {}", name);
            u32 buffer = value(a[first]), p = next++;
            auto it = storage_pointers.find(buffer);
            if (it == storage_pointers.end()) fatal(e->loc, "GPU: expected a storage buffer parameter");
            u32 index = value(a[first + 1]);
            if (kind == "Shared") put(code, OpAccessChain, {it->second, p, buffer, index});
            else put(code, OpAccessChain, {it->second, p, buffer, constant(ui, 0), index});
            if (load) put(code, OpLoad, {ret, id, p});
            else {
                Type* src = a[2]->ty;
                if (type(src->is_ptr() ? src->base : src) != ty) fatal(e->loc, "GPU: incompatible store");
                u32 v = value(a[2]);
                if (atomic) put(code, OpAtomicIAdd, {ui, id, p, constant(ui, ScopeDevice), constant(ui, 0), v});
                else put(code, OpStore, {p, v});
            }
            return ret ? id : 0;
        }
        if (a.size() == 1 && ((name == "gpu_as_float" && ret == fp && a[0]->ty->kind == T::UInt)
                          || (name == "gpu_as_uint" && ret == ui && a[0]->ty->kind == T::Float))) {
            put(code, OpBitcast, {ret, id, value(a[0])});
            return id;
        }
        if ((!lanes(ret) && ret != mat4) || a.size() <= first || (first && a[0]->kind != E::AddrOf))
            fatal(e->loc, "GPU: bad intrinsic signature for {}", name);
        usize n = a.size() - first;
        auto arg_type = [&](usize i) {
            Type* t = a[first + i]->ty;
            return type(t->is_ptr() ? t->base : t);
        };
        auto arg = [&](usize i) { return value(a[first + i]); };
        u32 left = arg_type(0);
        if (left == mat4 || ret == mat4) {
            if (name != "operator*" || n != 2 || left != mat4 || (ret != rgba && ret != mat4) || arg_type(1) != ret)
                fatal(e->loc, "GPU: expected float4x4 times float4 or float4x4");
            put(code, ret == mat4 ? OpMatrixTimesMatrix : OpMatrixTimesVector, {ret, id, arg(0), arg(1)});
            if (!contract) put(annotations, OpDecorate, {id, DecorationNoContraction});
        } else if (name == "gpu_texel" && n == 2 && arg_type(1) == xy
            && ((left == image && ret == rgba) || (left == depth && ret == fp))) {
            u32 tex = arg(0), at = next++, color = left == depth ? next++ : id;
            put(code, OpConvertFToU, {texel_xy, at, arg(1)});
            // Naga requires a signed mip level for textureLoad.
            if (!mip_zero) {
                u32 si = next++;
                put(types, OpTypeInt, {si, 32, 1});
                mip_zero = constant(si, 0);
            }
            put(code, OpImageFetch, {rgba, color, tex, at, ImageOperandsLodMask, mip_zero});
            if (left == depth) put(code, OpCompositeExtract, {fp, id, color, 0});
        } else if (name == "gpu_sample" || name == "gpu_sample_level" || name == "gpu_compare") {
            bool level = name == "gpu_sample_level", compare = name == "gpu_compare";
            bool raw_depth = level && left == depth;
            if (n != (level || compare ? 4 : 3) || left != (compare || raw_depth ? depth : image)
                || ret != (left == depth ? fp : rgba) || arg_type(1) != sampler || arg_type(2) != xy
                || (n == 4 && arg_type(3) != fp))
                fatal(e->loc, "GPU: bad intrinsic signature for {}", name);
            if (stage != ExecutionModelFragment && !level) fatal(e->loc, "GPU: implicit LOD sampling requires a fragment shader");
            // Evaluate even a conditional LOD or reference before OpSampledImage:
            // its consumer must be in the same basic block.
            u32 tex = arg(0), filter = arg(1), uv = arg(2), extra = n == 4 ? arg(3) : 0, pair = next++;
            put(code, OpSampledImage, {left == depth ? sampled_depth : sampled, pair, tex, filter});
            if (level) {
                u32 color = raw_depth ? next++ : id;
                put(code, OpImageSampleExplicitLod, {rgba, color, pair, uv, ImageOperandsLodMask, extra});
                if (raw_depth) put(code, OpCompositeExtract, {fp, id, color, 0});
            }
            else if (compare) put(code, OpImageSampleDrefImplicitLod, {ret, id, pair, uv, extra});
            else put(code, OpImageSampleImplicitLod, {ret, id, pair, uv});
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
        } else if ((name == "gpu_fwidth" || name == "gpu_ddx" || name == "gpu_ddy") && n == 1 && ret == left) {
            if (stage != ExecutionModelFragment) fatal(e->loc, "GPU: derivatives require a fragment shader");
            put(code, name == "gpu_ddx" ? OpDPdx : name == "gpu_ddy" ? OpDPdy : OpFwidth, {ret, id, arg(0)});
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
                if (!contract) put(annotations, OpDecorate, {id, DecorationNoContraction});
            } else {
                u32 ext = name == "gpu_pow" && n == 2 ? GLSLstd450Pow
                    : name == "gpu_clamp" && n == 3 ? GLSLstd450FClamp
                    : name == "gpu_floor" && n == 1 ? GLSLstd450Floor
                    : name == "gpu_min" && n == 2 ? GLSLstd450FMin
                    : name == "gpu_max" && n == 2 ? GLSLstd450FMax
                    : name == "gpu_abs" && n == 1 ? GLSLstd450FAbs
                    : name == "gpu_sqrt" && n == 1 ? GLSLstd450Sqrt
                    : name == "gpu_sin" && n == 1 ? GLSLstd450Sin
                    : name == "gpu_cos" && n == 1 ? GLSLstd450Cos
                    : name == "gpu_exp" && n == 1 ? GLSLstd450Exp
                    : name == "gpu_exp2" && n == 1 ? GLSLstd450Exp2
                    : name == "gpu_log2" && n == 1 ? GLSLstd450Log2
                    : name == "gpu_log" && n == 1 ? GLSLstd450Log
                    : name == "gpu_fract" && n == 1 ? GLSLstd450Fract
                    : name == "gpu_smoothstep" && n == 3 ? GLSLstd450SmoothStep
                    : name == "normalize" && first && n == 1 ? GLSLstd450Normalize
                    : name == "cross" && ret == xyz && n == 2 ? GLSLstd450Cross
                    : name == "mix" && n == 3 ? GLSLstd450FMix : 0;
                if (!ext) fatal(e->loc, "GPU: unsupported shader intrinsic {}", name);
                put(code, OpExtInst, {ret, id, glsl, ext}, args);
            }
        }
        return id;
    }

    // Only written graphics locals need storage. Hoist the pointer, not the
    // initialization: a declaration inside a loop runs on every iteration.
    void bind_local(Var* var, u32 init) {
        if (glsl && var->ty->kind == T::Ref && uniform(var->ty->base)) {
            uniforms[var] = init;
            return;
        }
        if (!glsl || !var->written) {
            locals[var] = init;
            return;
        }
        u32 ty = var->ty->is_struct() ? local_type(var->ty) : type(var->ty);
        if (!ty || ty == image || ty == depth || ty == sampler)
            fatal(var->loc, "GPU: expected a mutable scalar, vector, matrix or record");
        u32& ptr = function_pointers[ty];
        if (!ptr) put(types, OpTypePointer, {ptr = next++, StorageClassFunction, ty});
        u32 slot = slots[var] = next++;
        put(variables, OpVariable, {ptr, slot, StorageClassFunction});
        put(code, OpStore, {slot, init});
    }

    u32 read_local(Var* var, SrcLoc loc) {
        if (auto it = locals.find(var); it != locals.end()) return it->second;
        if (auto it = slots.find(var); it != slots.end()) {
            u32 id = next++;
            u32 ty = var->ty->is_struct() ? local_type(var->ty) : type(var->ty);
            put(code, OpLoad, {ty, id, it->second});
            return id;
        }
        fatal(loc, "GPU: unknown local or host global");
    }

    void update(Expr* e) {
        // Braced assignments and compound assignments with a call on the
        // right may first materialize that operand in a compiler temporary.
        if (e->kind == E::Comma && e->a->kind == E::Assign && e->a->a->kind == E::Var
            && e->a->a->var->is_temp && e->b->kind == E::Assign) {
            locals[e->a->a->var] = value(e->a->b);
            e = e->b;
        }
        if ((e->kind != E::Assign && e->kind != E::PreInc && e->kind != E::PostInc)
            || e->a->kind != E::Var || !slots.contains(e->a->var))
            fatal(e->loc, "GPU: expected assignment to an initialized local");
        u32 slot = slots[e->a->var], v;
        if (e->kind == E::Assign) v = value(e->b);
        else {
            if (e->a->ty->kind != T::UInt) fatal(e->loc, "GPU: expected an unsigned counter");
            v = next++;
            put(code, OpIAdd, {ui, v, value(e->a), constant(ui, u32(e->ival))});
        }
        put(code, OpStore, {slot, v});
    }

    u32 condition(Expr* e) {
        u32 v = value(e);
        if (!glsl || e->ty->kind == T::Bool) return v;
        bool floats = e->ty->kind == T::Float;
        if (!floats && e->ty->kind != T::UInt) fatal(e->loc, "GPU: expected a scalar condition");
        u32 id = next++;
        put(code, floats ? OpFUnordNotEqual : OpINotEqual, {boolean, id, v, constant(type(e->ty), 0)});
        return id;
    }

    u32 value(Expr* e) {
        u32 id = next++;
        // C++ materializes a conditional between two named vectors as
        // *(test ? &a : &b). Merge the values, never device pointers.
        Type* result_type = e->ty;
        if (glsl && e->kind == E::Deref && e->a->kind == E::Cond && lanes(graphics_type(e->ty)) > 1
            && e->a->b->kind == E::AddrOf && e->a->c->kind == E::AddrOf)
            e = e->a;
        switch (e->kind) {
            case E::AddrOf:
                if (glsl && local_type(e->a->ty)) return value(e->a);
                fatal(e->loc, "GPU: unsupported address");
            case E::Comma: {
                // Materialized records end in tmp or &tmp. The producer
                // must initialize that very temporary, never a user local.
                Expr* tmp = e->b->kind == E::AddrOf ? e->b->a : e->b;
                if (!glsl || tmp->kind != E::Var || !(tmp->var->prvalue || tmp->var->is_temp))
                    fatal(e->loc, "GPU: expected a temporary");
                // Empty resource tags copy as ((void)src, tmp), &tmp. Preserve
                // the original descriptor even though C++ copies no bytes.
                Expr* copy = e->a;
                if (tmp->var->is_temp == Var::call_copy && copy->kind == E::Comma
                    && copy->b->kind == E::Var && copy->b->var == tmp->var && copy->a->kind == E::Cast
                    && copy->a->ty->kind == T::Void && copy->a->a->ty->sd == tmp->ty->sd) {
                    u32 ty = graphics_type(tmp->ty);
                    if (storage_element(tmp->ty) || ty == image || ty == depth || ty == sampler)
                        return value(copy->a->a);
                }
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
                u32 ty = glsl ? local_type(e->ty) : 0;
                if (glsl && ty && wrappers.contains(e->ty->sd) && args.size() == 1) return value(args[0]);
                if (!ty || ty == image || ty == depth || ty == sampler)
                    fatal(e->loc, "GPU: expected a vector, matrix or shader record");
                Words parts;
                for (auto* arg : args) {
                    // A void initializer marks an unused alias in the union.
                    if (arg->kind == E::InitList && arg->ty->kind == T::Void) continue;
                    parts.push_back(value(arg));
                }
                if (parts.size() != (lanes(ty) ? lanes(ty) : e->ty->sd->fields.size()))
                    fatal(e->loc, "GPU: initialize every component of the vector or shader record");
                put(code, OpCompositeConstruct, {ty, id}, parts);
                return id;
            }
            case E::Float:
                if (e->ty->kind != T::Float) fatal(e->loc, "GPU: use a float literal");
                return constant(fp, std::bit_cast<u32>(float(e->fval)));
            case E::Int:
                if (glsl && e->ty->kind == T::Bool) {
                    put(types, e->ival ? OpConstantTrue : OpConstantFalse, {boolean, id});
                    return id;
                }
                if (e->ty->kind != T::UInt) fatal(e->loc, "GPU: use an unsigned literal");
                return constant(ui, u32(e->ival));
            case E::Var:
                return read_local(e->var, e->loc);
            case E::Member: case E::Deref: {
                if (glsl) {
                    if (e->kind == E::Deref && e->a->kind == E::Var && (local_type(e->ty) || storage_element(e->ty)))
                        return value(e->a);
                    if (e->kind == E::Member && wrappers.contains(e->a->ty->sd)) return value(e->a);
                    if (e->kind != E::Member) fatal(e->loc, "GPU: unsupported dereference");
                    Expr* root = e->a->kind == E::Deref ? e->a->a : e->a;
                    if (invocation && root->kind == E::Var && root->var == invocation) {
                        if (e->ival == 12) return local_index;
                        put(code, OpCompositeExtract, {ui, id, global_id, u32(e->ival / 4)});
                        return id;
                    }
                    if (load_uniform_field(e, id)) return id;
                    u32 parent = local_type(e->a->ty);
                    if (parent == mat4) put(code, OpCompositeExtract, {rgba, id, value(e->a), u32(e->ival / 16)});
                    else if (parent == uint4) put(code, OpCompositeExtract, {ui, id, value(e->a), u32(e->ival / 4)});
                    else if (lanes(parent) > 1) put(code, OpCompositeExtract, {fp, id, value(e->a), u32(e->ival / 4)});
                    else if (parent && (parent == output_type || records.contains(e->a->ty->sd))) {
                        const auto& fields = e->a->ty->sd->fields;
                        for (u32 i = 0; i < fields.size(); ++i) {
                            if (fields[i].offset != e->ival) continue;
                            put(code, OpCompositeExtract, {type(fields[i].ty), id, value(e->a), i});
                            return id;
                        }
                        fatal(e->loc, "GPU: unknown record field");
                    } else fatal(e->loc, "GPU: expected vector component, matrix column or record field");
                    return id;
                }
                u32 p = address(e);
                put(code, OpLoad, {type(e->ty), id, p, MemoryAccessAlignedMask, e->ty->align});
                return id;
            }
            case E::Cast:
                if (glsl && e->ty->kind == T::Bool) return condition(e->a);
                if (glsl && e->ty->kind == T::UInt && e->a->ty->kind == T::Float) {
                    put(code, OpConvertFToU, {ui, id, value(e->a)});
                    return id;
                }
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
                usize first = glsl && local_type(f->ty->base) ? 1 : 0;
                if (first && f->params.empty()) fatal(e->loc, "GPU: missing return slot");
                Words args;
                for (usize i = first; i < f->params.size(); ++i) {
                    Expr* arg = e->cargs()[i];
                    Type* param = f->params[i]->ty;
                    if (glsl && param->kind == T::Ref && uniform(param->base)) {
                        // Forward the descriptor, never a copy of the block or an arbitrary pointer.
                        if (arg->kind != E::Var || !uniforms.contains(arg->var) || !(param->pcv & Type::cv_const)
                            || arg->var->ty->base->sd != param->base->sd)
                            fatal(arg->loc, "GPU: pass a uniform block by const reference");
                        args.push_back(uniforms.at(arg->var));
                    } else args.push_back(value(arg));
                }
                active.insert(f);
                for (usize i = 0; i < args.size(); ++i) bind_local(f->params[first + i], args[i]);
                Var* saved_slot = result_slot;
                Var* saved_result = named_result;
                result_slot = first ? f->params[0] : nullptr;
                named_result = nullptr;
                u32 result = statement(f->body);
                result_slot = saved_slot;
                named_result = saved_result;
                active.erase(f);
                if (!result && f->ty->base->kind != T::Void) fatal(e->loc, "GPU: helper must end with a value");
                return result;
            }
            case E::LogNot:
                if (!glsl) fatal(e->loc, "GPU: unsupported expression {}", int(e->kind));
                put(code, OpLogicalNot, {boolean, id, condition(e->a)});
                return id;
            case E::LogAnd: case E::LogOr: {
                if (!glsl) fatal(e->loc, "GPU: unsupported expression {}", int(e->kind));
                u32 a = condition(e->a), left = block, rhs = next++, end = next++;
                bool both = e->kind == E::LogAnd;
                put(code, OpSelectionMerge, {end, 0});
                put(code, OpBranchConditional, {a, both ? rhs : end, both ? end : rhs});
                label(rhs);
                u32 b = condition(e->b), right = block;
                put(code, OpBranch, {end});
                label(end);
                put(code, OpPhi, {boolean, id, a, left, b, right});
                return id;
            }
            case E::Cond: {
                u32 test = condition(e->a), yes = next++, no = next++, end = next++;
                put(code, OpSelectionMerge, {end, 0});
                put(code, OpBranchConditional, {test, yes, no});
                label(yes);
                u32 a = value(e->b), left = block;
                put(code, OpBranch, {end});
                label(no);
                u32 b = value(e->c), right = block;
                put(code, OpBranch, {end});
                label(end);
                put(code, OpPhi, {type(result_type), id, a, left, b, right});
                return id;
            }
            case E::Neg:
                if (e->ty->kind != T::Float) fatal(e->loc, "GPU: expected float negation");
                put(code, OpFNegate, {fp, id, value(e->a)});
                return id;
            case E::Rem: case E::BitAnd: case E::BitOr: case E::BitXor: case E::Shl: case E::Shr: {
                Expr* rhs = e->b;
                bool shift = e->kind == E::Shl || e->kind == E::Shr;
                // The C++ front end normalizes shift counts to int.
                if (shift && rhs->kind == E::Cast && rhs->ty->kind == T::Int) rhs = rhs->a;
                bool literal_shift = shift && rhs->kind == E::Int;
                if (literal_shift && (rhs->ival < 0 || rhs->ival >= 32))
                    fatal(rhs->loc, "GPU: shift count must be in [0, 32)");
                if (e->kind == E::Rem && rhs->kind == E::Int && !rhs->ival)
                    fatal(rhs->loc, "GPU: modulo by zero");
                if (e->a->ty->kind != T::UInt || (!literal_shift && rhs->ty->kind != T::UInt))
                    fatal(e->loc, "GPU: expected unsigned operands");
                Op op = e->kind == E::Rem ? OpUMod : e->kind == E::BitAnd ? OpBitwiseAnd
                    : e->kind == E::BitOr ? OpBitwiseOr : e->kind == E::BitXor ? OpBitwiseXor
                    : e->kind == E::Shl ? OpShiftLeftLogical : OpShiftRightLogical;
                put(code, op, {ui, id, value(e->a), literal_shift ? constant(ui, u32(rhs->ival)) : value(rhs)});
                return id;
            }
            case E::Le: case E::Ge:
                if (!glsl) fatal(e->loc, "GPU: unsupported expression {}", int(e->kind));
                [[fallthrough]];
            case E::Add: case E::Sub: case E::Mul: case E::Div: case E::Lt: case E::Gt: case E::Eq: case E::Ne: {
                // The C++ front end represents !x as x == a signed zero,
                // without the usual arithmetic conversions on the operands.
                if (glsl && e->kind == E::Eq && e->b->kind == E::Int && e->b->ty->kind == T::Int && !e->b->ival) {
                    put(code, OpLogicalNot, {boolean, id, condition(e->a)});
                    return id;
                }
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
                    : e->kind == E::Le ? (floats ? OpFOrdLessThanEqual : OpULessThanEqual)
                    : e->kind == E::Ge ? (floats ? OpFOrdGreaterThanEqual : OpUGreaterThanEqual)
                    : e->kind == E::Add ? (floats ? OpFAdd : OpIAdd)
                    : e->kind == E::Sub ? (floats ? OpFSub : OpISub)
                    : e->kind == E::Mul ? (floats ? OpFMul : OpIMul) : (floats ? OpFDiv : OpUDiv);
                put(code, op, {type(e->ty), id, a, value(e->b)});
                if (!contract && e->ty->kind == T::Float) put(annotations, OpDecorate, {id, DecorationNoContraction});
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
                if (glsl && (s->var->ty->kind == T::Ref || s->var->ty->is_ptr()))
                    fatal(s->loc, "GPU: shader locals cannot alias other variables");
                Expr* init = s->expr;
                if (init && init->kind == E::Assign && init->a->kind == E::Var && init->a->var == s->var)
                    init = init->b;
                else if (!glsl || !init || init->kind != E::Comma || !local_type(s->var->ty))
                    fatal(s->loc, "GPU: initialize locals at declaration");
                bind_local(s->var, value(init));
                // Named return value optimization eliminates the final copy.
                if (glsl && s->var->in_return_slot) named_result = s->var;
                return 0;
            }
            case StmtKind::If: {
                if (s->els && !glsl) fatal(s->loc, "GPU: use a conditional expression for two alternatives");
                if (glsl && s->init) statement(s->init);
                u32 test = condition(s->expr), yes = next++, end = next++, no = s->els ? next++ : end;
                put(code, OpSelectionMerge, {end, 0});
                put(code, OpBranchConditional, {test, yes, no});
                label(yes);
                if (statement(s->body)) fatal(s->loc, "GPU: conditional return");
                put(code, OpBranch, {end});
                if (s->els) {
                    label(no);
                    if (statement(s->els)) fatal(s->loc, "GPU: conditional return");
                    put(code, OpBranch, {end});
                }
                label(end);
                return 0;
            }
            case StmtKind::For: {
                if (!glsl || !s->init || !s->expr || !s->step)
                    fatal(s->loc, "GPU: expected a counted graphics for loop");
                statement(s->init);
                u32 head = next++, test = next++, body = next++, step = next++, end = next++;
                put(code, OpBranch, {head});
                label(head);
                // A short-circuit test can itself open a selection construct.
                put(code, OpLoopMerge, {end, step, 0});
                put(code, OpBranch, {test});
                label(test);
                put(code, OpBranchConditional, {condition(s->expr), body, end});
                label(body);
                if (statement(s->body)) fatal(s->loc, "GPU: return inside loop");
                put(code, OpBranch, {step});
                label(step);
                update(s->step);
                put(code, OpBranch, {head});
                label(end);
                return 0;
            }
            case StmtKind::Expr: {
                Expr* e = s->expr;
                if (glsl) {
                    if (e->kind == E::Cast && e->ty->kind == T::Void) e = e->a;
                    if (e->kind == E::Call) {
                        value(e);
                        return 0;
                    }
                    if (e->kind == E::Comma && e->b->kind == E::Var && e->b->var->in_return_slot)
                        return value(e);
                    if (e->kind == E::Assign && e->a->kind == E::Deref && e->a->a->kind == E::Var
                        && e->a->a->var == result_slot) return value(e->b);
                    update(e);
                    return 0;
                }
                if (e->kind != E::Assign || (e->a->ty->kind != T::Float && e->a->ty->kind != T::UInt))
                    fatal(e->loc, "GPU: expected a scalar store");
                u32 v = value(e->b), p = address(e->a);
                put(code, OpStore, {p, v, MemoryAccessAlignedMask, e->a->ty->align});
                return 0;
            }
            case StmtKind::Return:
                if (s->expr && s->expr->ty->kind == T::Void) fatal(s->loc, "GPU: early return");
                if (s->expr) return value(s->expr);
                if (glsl && named_result) return read_local(named_result, s->loc);
                fatal(s->loc, "GPU: early return");
            case StmtKind::Empty: return 0;
            default: fatal(s->loc, "GPU: unsupported statement {}", int(s->kind));
        }
    }

    Words graphics(Func* entry, StringView name, ExecutionModel model) {
        stage = model;
        bool vertex = stage == ExecutionModelVertex, kernel = stage == ExecutionModelGLCompute;
        u32 group[3] = {};
        Words out{MagicNumber, 0x00010000, 0, 0, 0};
        put(out, OpCapability, {CapabilityShader});
        glsl = next++;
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
        put(types, OpTypeVector, {uint4 = next++, ui, 4});
        put(types, OpTypeVector, {texel_xy = next++, ui, 2});
        put(types, OpTypeMatrix, {mat4 = next++, rgba, 4});
        put(types, OpTypeImage, {image = next++, fp, Dim2D, 0, 0, 0, 1, ImageFormatUnknown});
        put(types, OpTypeImage, {depth = next++, fp, Dim2D, 1, 0, 0, 1, ImageFormatUnknown});
        put(types, OpTypeSampler, {sampler = next++});
        put(types, OpTypeSampledImage, {sampled = next++, image});
        put(types, OpTypeSampledImage, {sampled_depth = next++, depth});
        Type* ret = entry->ty->base;
        if (kernel && ret->kind != T::Void) fatal(entry->loc, "GPU: compute must return void");
        if (vertex || ret->kind != T::Void) {
            if (entry->params.empty() || !entry->params[0]->ty->is_ptr() || ret->kind != T::Struct || !ret->sd)
                fatal(entry->loc, "GPU: expected a float4 or shader output record");
            result_slot = entry->params[0];
        }
        auto global = [&](u32 ty, u32 storage, u32 decoration, u32 location) {
            u32 ptr = next++, id = next++;
            put(types, OpTypePointer, {ptr, storage, ty});
            put(types, OpVariable, {ptr, id, storage});
            put(annotations, OpDecorate, {id, decoration, location});
            if (storage == StorageClassInput || storage == StorageClassOutput) interface.push_back(id);
            return id;
        };
        // Vertex records start with clip position. Each remaining field is a
        // varying; in a fragment record every field is a color attachment.
        Words outputs, members;
        u32 result_type = graphics_type(ret);
        if (result_type == rgba) members.push_back(rgba);
        else if (result_slot) {
            auto* sd = ret->sd;
            if (result_type || sd->is_union || !sd->bases.empty() || sd->polymorphic || sd->fields.empty()
                || interner().name(sd->name) == "FragCoord")
                fatal(entry->loc, "GPU: expected a float4 or shader output record");
            if (vertex && graphics_type(sd->fields[0].ty) != rgba)
                fatal(entry->loc, "GPU: expected float4 or a vertex record starting with float4 position");
            for (const auto& field : sd->fields) {
                if (flat(field.ty) && (!vertex || members.empty())) fatal(entry->loc, "GPU: Flat is only for varyings");
                u32 ty = type(field.ty);
                if (!lanes(ty) || field.bit_width || field.in_union)
                    fatal(entry->loc, "GPU: expected floating-point output field");
                members.push_back(ty);
            }
            output_record = sd;
            put(types, OpTypeStruct, {output_type = next++}, members);
        }
        if (vertex) outputs.push_back(global(rgba, StorageClassOutput, DecorationBuiltIn, BuiltInPosition));
        u32 first = vertex ? 1 : 0;
        for (u32 i = first; i < members.size(); ++i) {
            outputs.push_back(global(members[i], StorageClassOutput, DecorationLocation, i - first));
            if (vertex) {
                bool constant = wrappers.contains(ret->sd->fields[i].ty->sd);
                if (constant) put(annotations, OpDecorate, {outputs.back(), DecorationFlat});
                varyings.push_back(lanes(members[i]) | (constant ? 8 : 0));
            }
        }
        put(code, OpFunction, {v, fn, 0, sig});
        label(next++);
        usize entry_start = code.size();
        auto binding = [&](i64 slot) {
            if (slot < 0 || slot > UINT32_MAX || !bindings.emplace(u32(slot), Words{}).second)
                fatal(entry->loc, "GPU: invalid or duplicate binding {}", slot);
            return u32(slot);
        };
        u32 location = 0, indices = 0;
        for (Var* p : entry->params) {
            if (p == result_slot) continue;
            Type* t = p->ty->kind == T::Ref ? p->ty->base : p->ty;
            if (kernel && t->is_struct() && t->sd && t->sd->tmpl && interner().name(t->sd->tmpl->name) == "Invocation") {
                auto* sd = t->sd;
                if (invocation || !p->ty->copy_in || sd->bindings.size() != 3
                    || sd->fields.size() != 4 || t->size != 16)
                    fatal(entry->loc, "GPU: expected one Invocation<X, Y, Z> by value");
                for (u32 i = 0; i < 4; ++i) if (sd->fields[i].ty->kind != T::UInt || sd->fields[i].offset != i * 4)
                    fatal(entry->loc, "GPU: invalid invocation layout");
                invocation = p;
                u32 capacity = 1024;
                for (u32 i = 0; i < 3; ++i) {
                    const auto& dim = sd->bindings[i].second;
                    if (dim.ty || dim.value <= 0 || dim.value > capacity)
                        fatal(entry->loc, "GPU: workgroup needs positive dimensions and at most 1024 lanes");
                    group[i] = u32(dim.value);
                    capacity /= group[i];
                }
                u32 vec = next++;
                put(types, OpTypeVector, {vec, ui, 3});
                put(code, OpLoad, {vec, global_id = next++, global(vec, StorageClassInput, DecorationBuiltIn, BuiltInGlobalInvocationId)});
                put(code, OpLoad, {ui, local_index = next++, global(ui, StorageClassInput, DecorationBuiltIn, BuiltInLocalInvocationIndex)});
                continue;
            }
            if (Type* element = storage_element(t)) {
                if (p->ty->kind == T::Ref && !p->ty->copy_in) fatal(entry->loc, "GPU: pass Storage by value");
                StringView kind = interner().name(t->sd->tmpl->name);
                bool shared = kind == "Shared", writable = kind != "Storage";
                if (writable && !kernel) fatal(entry->loc, "GPU: writable buffers require compute");
                i64 number = t->sd->bindings[1].second.value;
                u32 slot = shared ? u32(number) : binding(number);
                locals[p] = storage_buffer(element, slot, writable, shared);
                if (!shared) bindings[slot] = {StorageClassStorageBuffer, type(element)};
                continue;
            }
            if (uniform(t)) {
                auto& args = t->sd->bindings;
                if (!p->ty->copy_in || args.size() != 2 || args[1].second.ty || args[1].second.which != TArg::None)
                    fatal(entry->loc, "GPU: pass Uniform<T, Binding> by value");
                u32 slot = binding(args[1].second.value);
                u32 ty = uniform_block(t, bindings[slot]);
                u32 var = global(ty, StorageClassUniform, DecorationBinding, slot);
                put(annotations, OpDecorate, {var, DecorationDescriptorSet, 0});
                uniforms[p] = var;
                continue;
            }
            bool pixel = t->is_struct() && t->sd && interner().name(t->sd->name) == "FragCoord";
            bool facing = t->is_struct() && t->sd && interner().name(t->sd->name) == "FrontFacing";
            bool constant = flat(t);
            if (constant && stage != ExecutionModelFragment) fatal(entry->loc, "GPU: Flat is only for varyings");
            u32 ty = pixel ? rgba : facing ? boolean : type(t), var;
            if (vertex && p->ty->kind == T::UInt && indices < 2) {
                u32 builtin = indices++ ? BuiltInInstanceIndex : BuiltInVertexIndex;
                var = global(ui, StorageClassInput, DecorationBuiltIn, builtin);
            } else if (pixel || facing) {
                auto* sd = t->sd;
                if (stage != ExecutionModelFragment || wrappers.contains(sd) || sd->is_union || !sd->bases.empty() || sd->polymorphic
                    || sd->fields.size() != 1 || interner().name(sd->fields[0].name) != "value"
                    || type(sd->fields[0].ty) != ty)
                    fatal(entry->loc, "GPU: bad or duplicate fragment built-in {}", str(t));
                wrappers[sd] = ty;
                var = global(ty, StorageClassInput, DecorationBuiltIn, pixel ? BuiltInFragCoord : BuiltInFrontFacing);
            } else if (!kernel && lanes(ty)) {
                var = global(ty, StorageClassInput, DecorationLocation, location++);
                if (constant) put(annotations, OpDecorate, {var, DecorationFlat});
                if (!vertex) varyings.push_back(lanes(ty) | (constant ? 8 : 0));
            } else if (ty == image || ty == depth || ty == sampler) {
                u32 slot = binding(t->sd->bindings[0].second.value);
                bindings[slot] = {StorageClassUniformConstant, ty};
                var = global(ty, StorageClassUniformConstant, DecorationBinding, slot);
                put(annotations, OpDecorate, {var, DecorationDescriptorSet, 0});
            } else fatal(entry->loc, "GPU: unsupported stage input {}", str(t));
            u32 loaded = next++;
            put(code, OpLoad, {ty, loaded, var});
            bind_local(p, loaded);
        }
        if (!storage_pointers.empty()) {
            StringView ext = "SPV_KHR_storage_buffer_storage_class";
            Words words(ext.size() / 4 + 1, 0);
            std::memcpy(words.data(), ext.data(), ext.size());
            put(out, OpExtension, {}, words);
        }
        put(out, OpExtInstImport, {glsl, 0x4c534c47, 0x6474732e, 0x3035342e, 0}); // GLSL.std.450
        put(out, OpMemoryModel, {AddressingModelLogical, MemoryModelGLSL450});
        put(out, OpEntryPoint, {u32(stage), fn}, interface);
        if (kernel) {
            if (!invocation) fatal(entry->loc, "GPU: compute needs Invocation<X, Y, Z>");
            put(out, OpExecutionMode, {fn, ExecutionModeLocalSize, group[0], group[1], group[2]});
        } else if (!vertex) put(out, OpExecutionMode, {fn, ExecutionModeOriginUpperLeft});
        active.insert(entry);
        u32 result = statement(entry->body);
        if (result_slot && !result) fatal(entry->loc, "GPU: missing shader result");
        code.insert(code.begin() + entry_start, variables.begin(), variables.end());
        for (u32 i = 0; i < outputs.size(); ++i) {
            u32 part = result;
            if (output_record) put(code, OpCompositeExtract, {members[i], part = next++, result, i});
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
    vs.contract = fs.contract = opt.shader_contract;
    Words vert, frag;
    if (!opt.compute.empty()) {
        write_module(opt.output, vs.graphics(find_entry(functions, opt.compute), opt.compute, ExecutionModelGLCompute));
        return;
    }
    if (!opt.vertex.empty()) vert = vs.graphics(find_entry(functions, opt.vertex), opt.vertex, ExecutionModelVertex);
    if (!opt.fragment.empty()) frag = fs.graphics(find_entry(functions, opt.fragment), opt.fragment, ExecutionModelFragment);
    if (vert.empty() || frag.empty()) write_module(opt.output, vert.empty() ? frag : vert);
    else {
        // A shared vertex stage may export trailing values an overlay ignores.
        if (fs.varyings.size() > vs.varyings.size() || !std::equal(fs.varyings.begin(), fs.varyings.end(), vs.varyings.begin()))
            fatal("GPU: vertex outputs and fragment inputs must match by location, width and interpolation");
        for (const auto& [slot, layout] : vs.bindings) {
            auto it = fs.bindings.find(slot);
            if (it != fs.bindings.end() && it->second != layout)
                fatal("GPU: incompatible resource layouts at binding {}", slot);
        }
        write_module(opt.output + ".vertex.spv", vert);
        write_module(opt.output + ".fragment.spv", frag);
    }
}
}
