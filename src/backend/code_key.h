// MIT License, see LICENSE
// Copyright (c) 2026 Rysana, Inc.

// Included by each native emitter, inside its private namespace. Use
// ordinals rather than addresses: an edit may renumber strings, globals
// and call targets without changing how a function uses them.
template <class T>
struct Ordinals {
    Vec<T> list;
    UnorderedMap<T, i32> at;
    static constexpr usize few = 16;
    [[nodiscard]] i32 find(T x) const {
        if (list.size() <= few) {
            for (usize k = 0; k < list.size(); ++k)
                if (list[k] == x) return i32(k);
            return -1;
        }
        auto it = at.find(x);
        return it == at.end() ? -1 : it->second;
    }
    i32 ordinal(T x) {
        i32 k = find(x);
        if (k >= 0) return k;
        list.push_back(x);
        if (list.size() == few + 1)
            for (usize j = 0; j < list.size(); ++j) at.emplace(list[j], i32(j));
        else if (list.size() > few + 1) at.emplace(x, i32(list.size() - 1));
        return i32(list.size() - 1);
    }
    [[nodiscard]] usize size() const { return list.size(); }
};

struct CodeRefs {
    Ordinals<i32> globals, strings;
    Ordinals<Function*> callees;
};

struct KeyWords {
    Vec<u64> w;
    KeyWords& add_u64(u64 v) {
        w.push_back(v);
        return *this;
    }
    KeyWords& field(StringView s) {
        w.push_back(s.size());
        usize at = w.size();
        w.resize(at + (s.size() + 7) / 8, 0);
        if (!s.empty()) std::memcpy(w.data() + at, s.data(), s.size());
        return *this;
    }
};

void key_u64(KeyWords& h, u64 v) { h.add_u64(v); }
template <class List>
void key_bytes(KeyWords& h, const List& v) {
    h.field(StringView(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(v[0])));
}

void key_pieces(KeyWords& h, const Function& f) {
    h.add_u64(f.ret_pieces.size());
    for (const Function::RetPiece& r : f.ret_pieces)
        key_u64(h, u64(r.offset) | u64(u8(r.mem)) << 8 | u64(r.sign) << 16);
    h.add_u64(f.arg_pieces.size());
    for (const Function::ArgPiece& a : f.arg_pieces)
        key_u64(h, u64(a.param) | u64(a.align) << 8 | u64(a.p.offset) << 16 | u64(u8(a.p.mem)) << 24
                       | u64(a.p.sign) << 32);
}

u64 key_flags(const Function& f) {
    return u64(f.writes_other) | u64(f.raises_isa) << 1 | u64(f.avx512_target) << 2 | u64(f.is_runtime) << 3 | u64(f.grows) << 4
         | u64(f.declared_inline) << 5 | u64(f.in_class) << 6 | u64(f.always_inline) << 7 | u64(f.never_entered) << 8
         | u64(f.reg_ret) << 9 | u64(f.has_call_hi) << 10 | u64(f.weak_inline) << 11
         | u64(u8(f.allocator)) << 16 | u64(f.attrs) << 24 | u64(u8(f.dispatch_arg)) << 40
         | u64(f.ret_align) << 48 | u64(u8(f.ret_ty)) << 56;
}

void key_name(KeyWords& h, StringView n) {
    constexpr StringView mark = "__lambda";
    usize at = n.find(mark);
    if (at == StringView::npos) [[likely]] return void(h.field(n));
    String r;
    for (; at != StringView::npos; at = n.find(mark)) {
        r.append(n.substr(0, at + mark.size()));
        n.remove_prefix(min(n.find_first_not_of("0123456789", at + mark.size()), n.size()));
    }
    h.field(r.append(n));
}

void key_signature(KeyWords& h, const Function& f) {
    key_name(h, f.name);
    key_bytes(h, f.no_capture);
    key_u64(h, f.written_params);
    key_u64(h, key_flags(f) | u64(f.reachable) << 12);
    key_bytes(h, f.restrict_params);
    key_bytes(h, f.params);
    key_pieces(h, f);
    key_u64(h, u64(f.byval_plan));
    h.add_u64(f.local_consts.size());
    for (const Vec<u8>& c : f.local_consts) key_bytes(h, c);
}

void key_string(KeyWords& h, const Module& m, i64 s) {
    if (s < 0 || u64(s) >= m.strings.size()) return key_u64(h, ~u64{0});
    h.field(m.strings[s]);
}

void key_global(KeyWords& h, const Module& m, i64 g, bool bytes, const CodeRefs* refs = nullptr) {
    if (g < 0 || u64(g) >= m.globals.size()) return key_u64(h, ~u64{0});
    const Global& x = m.globals[g];
    usize dot = refs ? x.name.find_last_not_of("0123456789") : 0;
    key_name(h, dot + 1 < x.name.size() && dot && dot != StringView::npos && x.name[dot] == '.' ? StringView(x.name).substr(0, dot) : StringView(x.name));
    if (bytes) key_bytes(h, x.data);
    key_u64(h, u64(x.size) | u64(x.align) << 32);
    key_u64(h, u64(x.zero) | u64(x.tls) << 1);
    if (bytes) {
        key_u64(h, x.relocs.size());
        for (const Global::Reloc& r : x.relocs) {
            key_u64(h, r.offset);
            if (!refs || (r.string_index < 0) == (r.global_index < 0))
                key_u64(h, u64(r.string_index)), key_u64(h, u64(r.global_index));
            else if (r.string_index >= 0)
                key_string(h, m, r.string_index), key_u64(h, u64(refs->strings.find(r.string_index)) << 2 | 1);
            else
                key_global(h, m, r.global_index, false, refs), key_u64(h, u64(refs->globals.find(r.global_index)) << 2 | 2);
            key_u64(h, u64(r.addend));
        }
    }
}

template <bool exact>
Hash128 code_key_t(const Function& f, const Module& m, const CodegenOptions& o, StringView salt, CodeRefs& refs,
                   bool portable) {
    static thread_local KeyWords h;
    h.w.clear();
    h.field("ftlc function code 7").field(salt);
#if defined(FTL_ARCH_X64)
    key_u64(h, (o.isa & (Avx | Bmi | Bmi2 | Lzcnt)) | prefetchw_bit(m, f));
#else
    key_u64(h, u64(a64_lse));
    key_u64(h, tls_bound);
#endif
    key_u64(h, u64(o.optimize) | u64(o.stack_protector) << 5 | u64(o.frame_pointer) << 9 | u64(o.pie) << 10
                   | u64(o.native_object) << 11);
    key_u64(h, u64(m.avx2) | u64(m.zmm) << 1 | u64(m.popcnt) << 2 | u64(m.fma) << 3 | u64(m.avx512) << 4
                   | u64(m.null_checks) << 5 | u64(m.optimize_size) << 6);
    if (f.raises_isa) key_u64(h, f.target_isa);
    key_signature(h, f);
    if constexpr (exact)
        key_u64(h, m.isa), key_u64(h, u64(f.user_body));
    if constexpr (exact)
        if (f.is_runtime && !f.user_body && f.params.size() == 3 && f.name == "memmove")
            key_u64(h, any_of(m.funcs, [](const Function* g) {
                        return g->is_runtime && !g->user_body && g->name == "memcpy" && g->params.size() == 3;
                    }));
    key_u64(h, u64(f.next_id));
    h.add_u64(f.blocks.size());
    for (const Block* b : f.blocks) {
        key_u64(h, u64(b->id) | u64(b->cold) << 32 | u64(b->in_handler) << 33);
        if constexpr (exact)
            key_u64(h, u64(b->dispatch) | u64(b->hint_cold) << 1 | u64(b->vector_loop) << 2 | u64(b->likely_case) << 3),
                key_u64(h, b->count);
        key_u64(h, u64(b->rpo) | u64(u32(b->loop_depth)) << 32);
        key_u64(h, b->idom ? u64(b->idom->id) : ~u64{0});
        h.add_u64(b->preds.size());
        for (const Block* p : b->preds) key_u64(h, u64(p->id));
        h.add_u64(b->succs.size());
        for (const Block* p : b->succs) key_u64(h, u64(p->id));
        h.add_u64(b->insts.size());
        for (const Inst* i : b->insts) {
            key_u64(h, u64(u8(i->op)) | u64(u8(i->ty)) << 8 | u64(u8(i->mem)) << 16
                           | u64(i->mem_signed) << 24 | u64(i->dead) << 25 | u64(i->nsw) << 26 | u64(i->fresh) << 27
                           | u64(i->lifetime) << 28 | u64(i->boolean) << 29 | u64(i->tbaa) << 32
                           | u64(i->align_log) << 40 | std::min<u64>(i->ops.size(), 0xffff) << 48);
            if (i->ops.size() >= 0xffff) key_u64(h, i->ops.size());
            if constexpr (exact)
                key_u64(h, u64(i->inbounds) | u64(i->unpredictable) << 1 | u64(i->extent) << 2 | u64(i->int_addr) << 3
                               | u64(i->call_copy) << 4);
            key_u64(h, u64(u32(i->id)) | u64(i->block ? i->block->id : -1) << 32);
            if (i->op == Op::Call) {
                if (!i->callee) key_u64(h, ~u64{0});
                else {
                    usize n = refs.callees.size();
                    auto k = usize(refs.callees.ordinal(i->callee));
                    key_u64(h, u64(k) | u64(i->callee == &f) << 40);
                    if (refs.callees.size() > n) {
                        const Function& c = *i->callee;
                        key_name(h, c.name);
                        key_u64(h, u64(c.attrs) | u64(c.reg_ret) << 16 | u64(c.is_runtime) << 17
                                       | u64(c.fnptr_table.size()) << 18
                                       | u64(c.fnptr_unchecked) << 63);
                        if constexpr (exact) key_u64(h, u64(u8(c.dispatch_arg)));
                    }
                }
            } else if (!portable
                       || !(i->op == Op::GlobalAddr || i->op == Op::StrAddr || (i->op == Op::VConst && i->imm >= 0))) {
                key_u64(h, u64(i->imm));
            }
            if ((i->op == Op::GlobalAddr || i->op == Op::VConst) && i->imm >= 0) {
                usize n = refs.globals.size();
                key_u64(h, u64(refs.globals.ordinal(i32(i->imm))));
                if (refs.globals.size() > n || i->op == Op::VConst) key_global(h, m, i->imm, i->op == Op::VConst, portable ? &refs : nullptr);
            } else if (i->op == Op::StrAddr) {
                usize n = refs.strings.size();
                key_u64(h, u64(refs.strings.ordinal(i32(i->imm))));
                if (refs.strings.size() > n) key_string(h, m, i->imm);
            } else if (is_asm(i, AsmOp::Blob) || is_asm(i, AsmOp::NakedBlob)) {
                key_string(h, m, asm_arg(i) & ~asm_blob_dual);
            }
            auto op_id = [](const Inst* x) { return x ? u64(u32(x->id)) : u64{0xffffffff}; };
            usize n = i->ops.size(), k = 0;
            for (; k + 1 < n; k += 2) key_u64(h, op_id(i->ops[k]) | op_id(i->ops[k + 1]) << 32);
            if (k < n) key_u64(h, op_id(i->ops[k]));
        }
    }
    for (usize i = 0, n = refs.callees.size(); i < n; ++i)
        if (const auto& t = refs.callees.list[i]->fnptr_table; !t.empty() && t[0]) key_u64(h, u64(refs.callees.ordinal(t[0])));
    if (o.stack_protector && o.stack_chk_fail) key_u64(h, u64(refs.callees.ordinal(o.stack_chk_fail)));
    h.add_u64(f.switches.size());
    for (const SwitchTable& t : f.switches)
        key_u64(h, u64(t.begin) | u64(t.end) << 32), key_u64(h, u64(t.weights) | u64(t.in_range) << 32);
    h.add_u64(f.switch_cases.size());
    for (const SwitchCase& c : f.switch_cases) key_u64(h, c.lo), key_u64(h, c.hi), key_u64(h, c.succ);
    key_bytes(h, f.switch_weights);
    return Hasher().add(StringView(reinterpret_cast<const char*>(h.w.data()), h.w.size() * 8)).finish();
}
Hash128 code_key(const Function& f, const Module& m, const CodegenOptions& o, StringView salt, CodeRefs& refs,
                 bool portable = false, bool exact = true) {
    return exact ? code_key_t<true>(f, m, o, salt, refs, portable) : code_key_t<false>(f, m, o, salt, refs, portable);
}

void code_put(String& out, u64 v) { out.append(reinterpret_cast<const char*>(&v), 8); }

// The optimizer makes per-function vector constants and lookup tables.
// Replay those in order, before resolve_local_constants pools them across
// the module. The code contains local indices, not final pool addresses.
String pack_code(String code, const Function& f) {
    if (code.empty() || f.asm_impossible_at) return {};
    for (const auto& c : f.local_consts) {
        code.append(reinterpret_cast<const char*>(c.data()), c.size());
        code_put(code, c.size());
    }
    code_put(code, f.local_consts.size());
    return code;
}

bool unpack_constants(StringView& code, Vec<Vec<u8>>& constants) {
    auto pop = [&] {
        u64 n;
        std::memcpy(&n, code.data() + code.size() - 8, 8);
        code.remove_suffix(8);
        return n;
    };
    if (code.size() < 8) return false;
    u64 n = pop();
    if (n > code.size() / 8) return false;
    constants.resize(n);
    while (n) {
        if (code.size() < 8) return false;
        u64 bytes = pop();
        if (bytes > code.size()) return false;
        const auto* end = reinterpret_cast<const u8*>(code.data() + code.size());
        constants[--n].assign(end - bytes, end);
        code.remove_suffix(bytes);
    }
    return true;
}

static void key_callee_facts(KeyWords& h, const Function& c) {
    key_name(h, c.name);
    key_u64(h, c.target_isa);
    key_bytes(h, c.no_capture);
    key_u64(h, c.written_params);
    key_u64(h, key_flags(c) | u64(c.exc_entry_clear) << 12 | u64(c.keeps_exc_flag) << 13 | u64(c.exc_always) << 14
                   | u64(c.loops) << 15);
    key_u64(h, u64(c.ret_bool) | u64(c.vec_alloc) << 1 | u64(c.calls_vec_alloc) << 2 | u64(c.user_body) << 3
                   | u64(c.undefined) << 4 | u64(c.tmpl_inst) << 5 | u64(c.naked_asm) << 6 | u64(c.fnptr_thunk) << 7
                   | u64(c.fnptr_unchecked) << 8 | u64(c.may_div) << 9 | u64(c.stack_vectors) << 10
                   | u64(c.calls_setjmp) << 11 | u64(c.dispatch_targets) << 16 | u64(c.sret_size) << 32);
    key_bytes(h, c.restrict_params);
    key_bytes(h, c.deref_params);
    key_bytes(h, c.params);
    key_pieces(h, c);
    h.add_u64(c.fnptr_table.size());
    for (const Function* t : c.fnptr_table) key_name(h, t ? StringView(t->name) : StringView());
}

static void key_reached_globals(KeyWords& h, const Module& m, const CodeRefs& refs) {
    const Vec<i32>& named = refs.globals.list;
    Vec<i32> reached = named;
    UnorderedMap<i32, usize> seen;
    for (i32 g : named) seen.try_emplace(g, seen.size());
    for (usize k = 0; k < reached.size(); ++k) {
        auto g = usize(reached[k]);
        const Global& x = m.globals[g];
        if (k >= named.size())
            key_global(h, m, reached[k], true, &refs), key_u64(h, u64(x.readonly) | u64(x.lazy_guard) << 1);
        if (!x.readonly && (g >= m.written_globals.size() || m.written_globals[g])) continue;
        for (const Global::Reloc& r : x.relocs)
            if (r.global_index >= 0) {
                auto [it, fresh] = seen.try_emplace(r.global_index, seen.size());
                key_u64(h, it->second);
                if (fresh) reached.push_back(r.global_index);
            }
    }
}

static void collect_memo_calls(const Module& m, Vec<const Function*>& calls) {
    calls.clear();
    for (const Function* g : m.funcs)
        if (g->is_runtime
            && (g->name == "memset" || g->name == "memmove" || g->name == "__ftl_sincosf2" || g->name == "__ftl_sincos2"
                || g->name == "__ftl_fd_write"))
            calls.push_back(g);
}

struct MemoKey {
    Hash128 key, key_mem;
    CodeRefs refs;
    Vec<Function*> mem;

    String packed(StringView salt) const {
        Hash128 k = Hasher().field("code with constants").add(salt).add_u64(key.lo).add_u64(key.hi).finish();
        String out(16, '\0');
        std::memcpy(out.data(), &k.lo, 8);
        std::memcpy(out.data() + 8, &k.hi, 8);
        return out;
    }

    bool make(const Function& f, const Module& m, const CodegenOptions& opts, int level,
              const Vec<const Function*>& calls, bool exact) {
        refs = CodeRefs();
        Hash128 code = code_key(f, m, opts, "", refs, true, exact);
        static thread_local KeyWords h;
        h.w.clear();
        h.field("ftlc function memo 1").add_u64(code.lo).add_u64(code.hi);
        key_u64(h, u64(u8(level)) | u64(sanitize.checks) << 8 | u64(sanitize.abort) << 40);
        key_u64(h, u64(sanitize.trap) | u64(signed_wrap) << 1 | u64(rounding_math) << 2 | u64(profiling) << 3
                       | u64(m.main == &f) << 5 | u64(f.reachable) << 6
                       | u64(sanitize.cxx20_shift) << 7 | u64(plain_char_signed) << 8 | u64(f.o0_vector) << 9);
        key_u64(h, u64(m.exc_flag >= 0));
        key_global(h, m, m.exc_flag, true, &refs);
        if (exact) {
            key_callee_facts(h, f);
            key_u64(h, u64(f.may_rem) | u64(f.constant_p) << 1 | u64(f.no_popcnt) << 2 | u64(f.float_selects) << 3
                           | u64(m.gnu_vectors) << 4 | u64(f.align) << 8);
            key_u64(h, f.low_isa);
        }
        bool trig = false, trig2 = false;
        for (Function* c : refs.callees.list) {
            if (c->undefined) return false;
            key_callee_facts(h, *c);
            trig |= c->is_runtime && (c->name == "sinf" || c->name == "cosf");
            trig2 |= c->is_runtime && (c->name == "sin" || c->name == "cos");
        }
        for (i32 g : refs.globals.list) {
            const Global& x = m.globals[g];
            auto at = [](const Vec<u8>& v, i32 k) {
                return usize(k) < v.size() ? u64(v[k]) : 2;
            };
            key_global(h, m, g, x.readonly || at(m.written_globals, g) != 1, &refs);
            key_u64(h, u64(x.readonly) | u64(x.lazy_guard) << 1 | at(m.written_globals, g) << 8
                           | at(m.address_taken_globals, g) << 16);
            for (const Global::Reloc& r : x.relocs)
                if (r.global_index >= 0)
                    key_global(h, m, r.global_index, false, &refs), key_u64(h, at(m.written_globals, r.global_index));
                else if (r.string_index >= 0) h.field(m.strings[r.string_index]);
        }
        if (exact) key_reached_globals(h, m, refs);
        usize at = 0;
        auto runtime_calls = [&](bool memory, Hasher with) {
            for (const Function* g : calls) {
                int t = g->name == "__ftl_sincosf2" ? trig : g->name == "__ftl_sincos2" ? trig2 : -1;
                if (exact ? !memory && t != 0 : level > 0 && (t >= 0 ? t && !memory : g->name != "__ftl_fd_write" && memory))
                    h.field(g->name).add_u64(u64(g->user_body) | u64(g->params.size()) << 1);
            }
            return with.add(StringView(reinterpret_cast<const char*>(h.w.data() + at), (h.w.size() - at) * 8)).finish();
        };
        key = runtime_calls(false, Hasher()), at = h.w.size();
        key_mem = !exact && level > 0 ? runtime_calls(true, Hasher().add_u64(key.lo).add_u64(key.hi)) : key;
        mem.clear();
        for (const Function* g : calls)
            if (!exact && level > 0 && (g->name == "memset" || g->name == "memmove")) mem.push_back(const_cast<Function*>(g));
        return true;
    }
};
