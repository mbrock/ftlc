// MIT License, see LICENSE

namespace Live {
using namespace Ftl;

// This index never leaves the edit session. Function and global ordinals are
// local to a single parser checkpoint, not symbol names or a disk cache ABI.
struct Build {
    EditBodies source;
    Backend::LiveLink link;
    Vec<Func*> definitions, changed;
    Vec<Hash128> bodies;
    Hash128 declarations;
    UnorderedMap<Func*, IR::Function*> symbols;
    Vec<IR::Function*> functions, getters;
    Vec<u64> index;
    Vec<u8> resident;
    usize function_start = 0, global_start = 0;

    void restore(StringView bytes) {
        if (bytes.size() < 5 * sizeof(u64) || bytes.size() % sizeof(u64)) fatal("--live: missing host index");
        index.resize(bytes.size() / sizeof(u64));
        std::memcpy(index.data(), bytes.data(), bytes.size());
        function_start = 5 + index[2] * 3;
        global_start = function_start + index[3] * 3;
        if (index.size() != global_start + index[4] || source.prefix.size() > index[3]) fatal("--live: incomplete host index");
        resident.resize(index[3]);
        for (usize k = 0; k < resident.size(); ++k) resident[k] = index[function_start + k * 3 + 1] != 0;
        // Seed the parent, once, with the facts the host used at its call
        // sites. A previously unreachable helper may now have its own new
        // callees, so analyse it alongside the freshly parsed bodies.
        for (usize k = 0; k < source.prefix.size(); ++k) {
            if (!resident[k]) source.prefix[k] = nullptr;
            if (auto* f = source.prefix[k]) {
                u64 facts = index[function_start + k * 3 + 2];
                f->may_throw = facts & 1;
                f->exc_checks = facts & 2;
            }
        }
        source.reuse_exceptions = true;
    }

    void scan(Program& prog, IR::LowerOptions& opts) {
        auto tokens = [&](usize start, usize end, Hasher& h) {
            for (usize k = start; k < end; ++k) {
                const Token& t = source.tokens[k];
                h.add_u64(u64(t.kind) | (u64(t.suffix) << 8));
                if (t.kind == Tok::Ident) h.field(interner().name(t.sym));
                else if (t.kind == Tok::StrLit) h.field((*prog.strings)[t.str]);
                else if (t.kind == Tok::IntLit || t.kind == Tok::FloatLit || t.kind == Tok::CharLit)
                    h.add_u64(u64(t.ival));
                if (t.spelling) h.field((*prog.strings)[t.spelling - 1]);
            }
        };
        Hasher outside;
        usize cursor = 0;
        sort(source.bodies, [](const auto& a, const auto& b) { return a.begin < b.begin; });
        for (usize k = 0, next; k < source.bodies.size(); k = next) {
            auto [f, begin, end] = source.bodies[k];
            next = k + 1;
            while (next < source.bodies.size() && source.bodies[next].begin < end) ++next;
            // A nested body may have a different lifetime from its enclosing
            // function (closures, local classes, templates, coroutines).
            if (next != k + 1 || !f->body || f->link || f->runtime || f->implicit || f->tmpl_inst || f->inst_of
                || f->constexpr_kind >= 2 || f->written_auto || f->is_ctor || f->method == S_dtor || f->in_class || f->always_inline
                || f == prog.main || interner().name(f->name) == "main" || source.tokens[begin].kind != Tok::LBrace
                || source.tokens[end - 1].kind != Tok::RBrace) continue;
            bool local = false;
            for (usize j = begin; j < end; ++j) {
                const Token& t = source.tokens[j];
                if (t.kind == Tok::KwStatic || t.kind == Tok::KwStruct || t.kind == Tok::KwClass
                    || (t.kind == Tok::Ident && (t.sym == S_thread_local || t.sym == S_asm || t.sym == S_throw
                        || t.sym == S_try || t.sym == S_catch || interner().name(t.sym).starts_with("co_")))) local = true;
            }
            if (local) continue;
            tokens(cursor, begin, outside);
            outside.add_u64(~u64{0}).field(interner().name(f->name));
            Hasher body;
            tokens(begin, end, body);
            bodies.push_back(body.finish());
            definitions.push_back(f);
            cursor = end;
        }
        tokens(cursor, source.tokens.size(), outside);
        for (usize k = source.prefix.size(); k < prog.funcs.size(); ++k) {
            Func* f = prog.funcs[k];
            f->id = i32(k);
            outside.field(signature(f)).field(str(f->ty->base)).add_u64(f->const_method | (f->ref_qual << 1));
        }
        for (Func* f : definitions) outside.add_u64(u64(f->id));
        // A C++ function pointer is an ordinal in FTLC, not a native address.
        // Reject changes to the dispatch mapping, even at constant cardinality.
        outside.add_u64(prog.fn_by_id.size());
        for (Func* f : prog.fn_by_id) outside.add_u64(u64(f->id));
        for (Var* v : prog.globals)
            outside.field(interner().name(v->name)).add_u64(v->ty->size).add_u64(v->tls | v->ty->align << 1);
        declarations = outside.finish();
        if (!link.revision) {
            if (bodies.empty()) fatal("--live: no editable function bodies in the last input");
            if (bodies.size() > 4096) fatal("--live: too many live definitions");
        } else {
            if (index[3] != prog.funcs.size() || index[4] != prog.globals.size())
                EditInput::restart("set of functions or globals changed; rebuild the live host");
            if (index[0] != declarations.lo || index[1] != declarations.hi || bodies.size() != index[2])
                EditInput::restart("declaration or unsupported function body changed; rebuild the live host");
            for (usize k = 0; k < bodies.size(); ++k)
                if (index[5 + k * 3] != bodies[k].lo || index[6 + k * 3] != bodies[k].hi) {
                    if (!index[7 + k * 3]) EditInput::restart("function was not linked into the live host");
                    changed.push_back(definitions[k]);
                }
            opts.patch = &changed;
            opts.resident = &resident;
            opts.call_scan = false;
            opts.reached = nullptr;
        }
        opts.live_symbols = &symbols;
    }

    void bind(Program& prog, IR::Module& m, Vec<IR::UndefinedUse>& undefined) {
        m.live = true;
        const bool patch = link.revision != 0;
        auto lookup = [&](Func* f) -> IR::Function* {
            auto it = symbols.find(f);
            return it == symbols.end() ? nullptr : it->second;
        };
        for (Func* f : definitions) link.slots.push_back(!patch || contains(changed, f) ? lookup(f) : nullptr);
        if (!patch) {
            erase_if(undefined, [&](const IR::UndefinedUse& u) {
                if (u.irf->name != "__ftl_live_anchor") return false;
                link.anchor = u.irf;
                return true;
            });
            auto it = find(m.globals, "__ftl_live_state", &IR::Global::name);
            if (!link.anchor || it == m.globals.end() || it->size != 40 || it->tls || it->readonly)
                fatal("--live: include the live host and poll it at a safe boundary");
            link.state = i32(it - m.globals.begin());
        } else if (!m.callbacks.empty() || !m.host_exports.empty()) {
            EditInput::restart("new host callback");
        }
        function_start = 5 + bodies.size() * 3;
        global_start = function_start + prog.funcs.size() * 3;
        if (!patch) {
            index.resize(global_start + m.globals.size());
            index[0] = declarations.lo, index[1] = declarations.hi, index[2] = bodies.size();
            index[3] = prog.funcs.size(), index[4] = m.globals.size();
            functions.resize(prog.funcs.size());
        }
        for (usize k = 0; k < prog.funcs.size(); ++k) {
            Func* f = prog.funcs[k];
            u64 facts = f->may_throw | f->exc_checks << 1 | f->strict_noexcept << 2;
            if (f->link) facts |= u64(f->link->id + 1) << 3;
            u64& host = index[function_start + k * 3 + 2];
            if (!patch) host = facts;
            else if (facts != host && (resident[k] || (facts >> 3) != (host >> 3)))
                EditInput::restart((signature(f) + ": exception behavior or binding changed; rebuild the live host").c_str());
        }
        for (auto& [f, ir] : symbols) {
            if (f->id < 0 || usize(f->id) >= prog.funcs.size() || prog.funcs[f->id] != f)
                EditInput::restart("unindexed function");
            usize k = usize(f->id);
            Hasher h;
            h.field(ir->name).add_u64(u64(f->id));
            h.add_u64(u64(ir->ret_ty)).add_u64(ir->sret_size);
            for (IR::Ty param : ir->params) h.add_u64(u64(param));
            usize at = function_start + 3 * k;
            if (!patch) {
                functions[k] = ir;
                index[at] = h.finish().lo;
            } else {
                // Previously unreachable helpers are emitted into this revision
                // too. Stop lowering only at a real entry in the running host.
                if (!resident[k] && f->body) continue;
                if (index[at] != h.finish().lo)
                    EditInput::restart((ir->name + ": function ABI or dispatch changed").c_str());
                link.imports[ir] = i64(index[at + 1]) - 1;
            }
        }
        // The host owns all mutable state, including TLS. Address getters
        // execute on the calling thread, never on the thread doing the load.
        getters.resize(m.globals.size());
        for (IR::Function* f : m.funcs)
            for (IR::Inst* i : IR::insts_of(*f)) {
                if (i->op != IR::Op::GlobalAddr || i->imm < 0) continue;
                usize g = usize(i->imm);
                IR::Function*& get = getters[g];
                if (!get) {
                    get = arena().make<IR::Function>();
                    get->name = "__ftl_live_global." + std::to_string(g);
                    get->ret_ty = IR::ptr_ty;
                    if (!patch) {
                        IR::IRBuilder b(*get, get->new_block());
                        IR::Inst* addr = b.make(IR::Op::GlobalAddr, IR::ptr_ty);
                        addr->imm = i64(g);
                        b.make(IR::Op::Ret, IR::Ty::None, {addr});
                    } else {
                        if (!index[global_start + g]) EditInput::restart("new global reference");
                        link.imports[get] = i64(index[global_start + g]) - 1;
                    }
                }
                if (patch) i->op = IR::Op::Call, i->imm = 0, i->callee = get;
            }
        if (!patch)
            for (auto* get : getters)
                if (get) m.funcs.push_back(get);
        std::fprintf(stderr, "ftlc: live %s: %zu editable definition%s, %zu function%s lowered\n",
                     patch ? "update" : "host", definitions.size(), definitions.size() == 1 ? "" : "s",
                     m.funcs.size(), m.funcs.size() == 1 ? "" : "s");
    }

    void save(int fd) {
        auto entry = [](IR::Function* f) { return f ? u64(f->text_pos + 1) : 0; };
        for (usize k = 0; k < bodies.size(); ++k) {
            index[5 + k * 3] = bodies[k].lo, index[6 + k * 3] = bodies[k].hi;
            index[7 + k * 3] = entry(link.slots[k]);
        }
        for (usize k = 0; k < functions.size(); ++k) index[function_start + k * 3 + 1] = entry(functions[k]);
        for (usize k = 0; k < getters.size(); ++k) index[global_start + k] = entry(getters[k]);
        write_all(fd, StringView(reinterpret_cast<const char*>(index.data()), index.size() * sizeof(u64)));
    }
};
}
