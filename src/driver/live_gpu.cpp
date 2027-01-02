// MIT License, see LICENSE
// A compute-only experiment. Read the checked C++ tree before the native
// lowerer discards element types, structure layouts and structured branches.
#include <spirv/unified1/spirv.hpp>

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

    u32 value(Expr* e) {
        u32 id = next++;
        switch (e->kind) {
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
                u32 p = address(e);
                put(code, OpLoad, {type(e->ty), id, p, MemoryAccessAlignedMask, e->ty->align});
                return id;
            }
            case E::Cast:
                if (e->ty->kind == e->a->ty->kind && !e->ty->is_ptr()) return value(e->a);
                fatal(e->loc, "GPU: unsupported conversion from {} to {}", str(e->a->ty), str(e->ty));
            case E::Call: {
                Func* f = e->fn;
                if (!f || !f->body || e->cargs().size() != f->params.size() || !active.insert(f).second)
                    fatal(e->loc, "GPU: expected a nonrecursive helper with a definition");
                Vec<u32> args;
                for (Expr* arg : e->cargs()) args.push_back(value(arg));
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
            case StmtKind::Decl:
                if (!s->expr || s->expr->kind != E::Assign || s->expr->a->kind != E::Var || s->expr->a->var != s->var)
                    fatal(s->loc, "GPU: initialize locals at declaration");
                locals[s->var] = value(s->expr->b);
                return 0;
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
                if (e->kind != E::Assign || (e->a->ty->kind != T::Float && e->a->ty->kind != T::UInt))
                    fatal(e->loc, "GPU: expected a scalar store");
                u32 v = value(e->b), p = address(e->a);
                put(code, OpStore, {p, v, MemoryAccessAlignedMask, e->a->ty->align});
                return 0;
            }
            case StmtKind::Return:
                if (s->expr) return value(s->expr);
                fatal(s->loc, "GPU: early return");
            case StmtKind::Empty: return 0;
            default: fatal(s->loc, "GPU: unsupported statement {}", int(s->kind));
        }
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
        put(code, OpReturn, {});
        put(code, OpFunctionEnd, {});
        out[3] = next;
        for (auto* section : {&annotations, &types, &code})
            for (u32 word : *section) out.push_back(word);
        write_output_file(path.c_str(), {StringView(reinterpret_cast<const char*>(out.data()), out.size() * 4)}, false);
    }
};

void compile(const Vec<Func*>& functions, StringView name, const String& path) {
    Func* kernel = nullptr;
    for (auto* f : functions) if (interner().name(f->name) == name) {
        if (kernel) fatal(f->loc, "GPU: ambiguous entry {}", name);
        kernel = f;
    }
    if (!kernel) fatal("GPU: no live function named {}", name);
    Module{}.generate(kernel, path);
}
}
