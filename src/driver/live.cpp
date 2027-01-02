// MIT License, see LICENSE

namespace Live {
using namespace Ftl;

// Lookup can change a call without changing any token in its caller.
// Compare the bound operands too: a different conversion, a folded sizeof
// or a failed requires-expression may leave no direct call to observe.
// All identities here are ordinals in the guarded host, never addresses.
struct BoundBody {
    const Program& prog;
    const UnorderedMap<Var*, usize>& globals;
    Hasher h;

    void expr(const Expr* e) {
        for (; e; e = e->a) {
            h.add_u64(u64(e->kind) | (u64(e->bit_offset) << 8) | (u64(e->bit_width) << 16) | (u64(e->in_union) << 24)
                      | u64(e->b != nullptr) << 25 | u64(e->third() != nullptr) << 26 | u64(e->cargs().size()) << 32);
            if (e->ty) h.add_u64(e->ty->word()).add_u64(u64(e->ty->size) | u64(e->ty->align) << 32);
            if (e->kind == ExprKind::Call || e->kind == ExprKind::FuncRef) {
                Func* f = e->fn;
                while (f && f->link) f = f->link;
                h.add_u64(f ? u64(f->id) + 1 : 0);
            } else if (e->kind == ExprKind::Var) {
                Var* v = e->var;
                if (v->global) {
                    while (v->alias) v = v->alias;
                    auto it = globals.find(v);
                    h.field(interner().name(v->name)).add_u64(it != globals.end() ? it->second : SIZE_MAX);
                } else h.add_u64(u64(v->id));
            } else if (e->kind == ExprKind::Str) h.field((*prog.strings)[e->ival]);
            else if (e->kind == ExprKind::Syscall && (asm_kind(e) == AsmOp::Blob || asm_kind(e) == AsmOp::NakedBlob)) {
                // Adding a string literal can also renumber inline assembly.
                h.add_u64(u64(asm_kind(e))).add_u64(asm_arg(e) & asm_blob_dual);
                h.field((*prog.strings)[asm_arg(e) & ~asm_blob_dual]);
            } else h.add_u64(u64(e->ival));
            if (e->b) expr(e->b);
            if (e->third()) expr(e->third());
            if (e->body_stmt()) stmt(e->body_stmt());
            for (Expr* a : e->cargs()) expr(a);
        }
        h.add_u64(~u64{0});
    }

    void stmt(const Stmt* s) {
        if (!s) return void(h.add_u64(~u64{0}));
        h.add_u64(u64(s->kind));
        if (s->kind == StmtKind::Case) h.add_u64(s->is_default).add_u64(u64(s->case_value));
        if (s->kind == StmtKind::Label || s->kind == StmtKind::Goto) h.add_u64(u64(s->label));
        if (s->kind == StmtKind::Decl && s->var) h.add_u64(u64(s->var->id));
        expr(s->expr);
        expr(s->step_expr());
        stmt(s->init);
        stmt(s->body);
        stmt(s->else_stmt());
        h.add_u64(s->clist().size());
        for (Stmt* child : s->clist()) stmt(child);
    }
};

// This index never leaves the edit session. Function and global ordinals are
// local to a single parser checkpoint, not symbol names or a disk cache ABI.
struct Build {
    EditBodies source;
    Backend::LiveLink link;
    Vec<Func*> definitions, changed;
    Vec<u8> carried;
    Vec<Hash128> bodies;
    Vec<Hash128> layouts;
    Vec<Pair<usize, usize>> closures;
    Hash128 declarations;
    Hasher inputs;
    struct Leaf {
        usize begin, end, index;
        SrcLoc loc;
        bool function;
        Expr* number = nullptr;
        Var* image = nullptr;
    };
    struct File {
        String path, text, signature;
        bool main = false;
        UnorderedSet<u32> macros;
        Vec<usize> lines;
        Vec<Leaf> leaves;
    };
    UnorderedMap<String, usize> watched;
    Vec<File> files;
    UnorderedMap<Func*, IR::Function*> symbols;
    Vec<IR::Function*> functions, getters;
    Vec<u64> index;
    Vec<u8> resident;
    usize function_start = 0, global_start = 0;

    // The declaration guard fixes the types. Identify a query by the
    // function ordinal, evaluation mode and the converted argument bits.
    // A use is a live slot plus its observation number, not a line number.
    using Query = Array<u64, 5>;
    struct QueryHash {
        usize operator()(const Query& q) const {
            Hasher hash;
            for (u64 w : q) hash.add_u64(w);
            return hash.finish().lo;
        }
    };
    struct Value {
        u64 bits = 0;
        UnorderedSet<u64> users;
        // These pointers are private to the post-parse checkpoint. Only
        // ordinals and bits travel back to the preprocessor checkpoint.
        Vec<EditBodies::Read> reads;
        Vec<Expr*> targets;
    };
    using Graph = UnorderedMap<Query, Value, QueryHash>;
    Graph values;

    void restore(StringView bytes) {
        if (bytes.size() < 5 * sizeof(u64) || bytes.size() % sizeof(u64)) fatal("--live: missing host index");
        index.resize(bytes.size() / sizeof(u64));
        std::memcpy(index.data(), bytes.data(), bytes.size());
        function_start = 5 + index[2] * 3;
        global_start = function_start + index[3] * 3;
        usize end = global_start + index[4];
        if (index.size() < end + 2 || index[end] != index.size() - end || source.prefix.size() > index[3]
            || index[end + 1] > (index.size() - end - 2) / 2)
            fatal("--live: incomplete host index");
        layouts.resize(index[end + 1]);
        usize at = end + 2;
        for (auto& h : layouts) h = {index[at], index[at + 1]}, at += 2;
        while (at < index.size()) {
            Query q;
            if (index.size() - at < q.size() + 2) fatal("--live: incomplete query");
            for (u64& w : q) w = index[at++];
            Value& v = values[q];
            v.bits = index[at++];
            usize uses = index[at++];
            if (uses > index.size() - at) fatal("--live: incomplete query edges");
            while (uses--) v.users.insert(index[at++]);
        }
        index.resize(end);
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

    void dependencies(Program& prog, Vec<u8>& dirty) {
        if (values.empty() && source.observations.empty()) return;
        Graph fresh;
        UnorderedMap<Func*, usize> slots;
        for (usize k = 0; k < definitions.size(); ++k) slots[definitions[k]] = k + 1;
        Vec<u32> ordinal(definitions.size() + 1);
        for (const auto& use : source.observations) {
            // Slot zero owns all observations outside replaceable bodies:
            // layouts, initializers, templates and other opaque contexts.
            usize slot = slots[use.user];
            u64 edge = u64(slot) << 32 | ordinal[slot]++;
            Query q{use.mode};
            if (Func* f = use.callee) {
                if (usize(f->id) >= prog.funcs.size() || prog.funcs[f->id] != f) EditInput::restart("unindexed constexpr call");
                q[0] |= (u64(f->id) + 1) << 8;
                std::copy_n(use.args, 4, q.begin() + 1);
            } else if (use.mode == EditBodies::Constant) {
                q[1] = u64(use.args[0]);
            } else q[1] = edge;
            Value& v = fresh[q];
            if (!v.users.empty() && v.bits != u64(use.result)) EditInput::restart("inconsistent constexpr result");
            v.bits = u64(use.result);
            v.users.insert(edge);
            if (use.callee && source.capture_folds) v.reads.push_back({use.user, use.folded});
        }
        usize affected = 0;
        auto invalidate = [&](u64 edge) {
            usize slot = edge >> 32;
            if (!slot || slot > dirty.size()) EditInput::restart("value escaped a live body; rebuild the live host");
            if (!dirty[slot - 1]) ++affected;
            dirty[slot - 1] = 1;
        };
        if (link.revision) {
            // Reconcile with the host, never with a possibly skipped save.
            // An unchanged result discharges every matching edge. Changed,
            // removed and newly observed results must all reach their users.
            // Preserve both graphs. A successful full recheck may itself
            // become the starting point for the next numeric edit.
            auto difference = [&](const Graph& from, const Graph& to) {
                for (const auto& [q, v] : from) {
                    auto it = to.find(q);
                    bool same = it != to.end() && it->second.bits == v.bits;
                    for (u64 edge : v.users)
                        if (!same || !it->second.users.contains(edge)) invalidate(edge);
                }
            };
            difference(values, fresh);
            difference(fresh, values);
        }
        std::fprintf(stderr, "ftlc: live dependencies: queries=%zu observations=%zu memo_hits=%zu affected=%zu\n",
                     fresh.size(), source.observations.size(), source.memo_hits, affected);
        if (!link.revision || source.capture_folds) values = std::move(fresh);
    }

    static bool instance(Func* f) {
        return f->tmpl_inst || f->inst_of || (f->cls && f->cls->sd && f->cls->sd->tmpl);
    }

    void scan(Program& prog, IR::LowerOptions& opts) {
        auto selected = [&](usize at) {
            if (watched.empty()) return true;
            const char* file;
            u32 line;
            return diag_line_file(source.tokens[at].line, &file, &line) && watched.contains(file);
        };
        // A namespace constant with storage observable by the host cannot
        // change. For purely folded integers the users own the emitted bits.
        // Keep the declaration itself (including its type) in the guard.
        UnorderedMap<usize, usize> initializers;
        UnorderedMap<Var*, usize> globals;
        for (usize k = 0; k < prog.globals.size(); ++k) {
            Var* v = prog.globals[k];
            globals[v] = k;
            auto it = source.constants.find(v);
            if (it == source.constants.end()) continue;
            auto& [begin, end, reads] = it->second;
            if (!selected(begin) || reads.empty() || v->referenced || v->addr_taken || v->written || v->alias
                || !v->const_init || !v->crelocs().empty()) continue;
            initializers[begin] = end;
            for (const auto& read : reads)
                source.observations.push_back({read.user, nullptr, EditBodies::Constant, v->const_value, {i64(k)}});
        }
        for (Func* f : prog.funcs)
            for (usize p : f->defaults) {
                if (p <= source.first || p - source.first + 1 >= source.tokens.size()) continue;
                usize k = p - source.first;
                const Token& t = source.tokens[k];
                Tok next = source.tokens[k + 1].kind;
                if (t.kind == Tok::IntLit && !t.suffix && u64(t.ival) <= INT32_MAX && selected(k)
                    && (next == Tok::RParen || next == Tok::Comma)) initializers[k] = k + 1;
            }
        for (auto [pos, user] : source.defaults)
            if (initializers.contains(pos))
                source.observations.push_back({user, nullptr, EditBodies::Default, source.tokens[pos].ival});
        UnorderedSet<u32> imported;
        for (usize k : source.imports)
            if (selected(k)) imported.insert(source.tokens[k + 3].sym);
        auto tokens = [&](usize start, usize end, Hasher& h) {
            for (usize k = start; k < end; ++k) {
                const Token& t = source.tokens[k];
                if (t.kind == Tok::KwUsing && source.imports.contains(k) && selected(k) && k + 5 <= end) {
                    k += 4;
                    continue;
                }
                if (k && source.tokens[k - 1].kind == Tok::Assign) {
                    if (auto it = initializers.find(k); it != initializers.end()) {
                        if (it->second > end) EditInput::restart("overlapping initializer");
                        h.add_u64(~u64{1});
                        k = it->second - 1;
                        continue;
                    }
                }
                h.add_u64(u64(t.kind) | (u64(t.suffix) << 8));
                if (t.kind == Tok::Ident) h.field(interner().name(t.sym));
                else if (t.kind == Tok::StrLit) h.field((*prog.strings)[t.str]);
                else if (t.kind == Tok::IntLit || t.kind == Tok::FloatLit || t.kind == Tok::CharLit)
                    h.add_u64(u64(t.ival));
                if (t.spelling) h.field((*prog.strings)[t.spelling - 1]);
            }
        };
        Hasher outside = inputs;
        UnorderedSet<Func*> consumers;
        if (!watched.empty())
            for (const auto& use : source.observations)
                if (use.callee || use.mode == EditBodies::Constant || use.mode == EditBodies::Default) consumers.insert(use.user);
        for (usize k = source.prefix.size(); k < prog.funcs.size(); ++k) prog.funcs[k]->id = i32(k);
        // Layouts belong to the host. Two records can have identical size
        // and alignment but disagree on a field, a base or a virtual slot.
        if (link.revision && layouts.size() != source.layouts.size())
            EditInput::restart("set of class layouts changed; rebuild the live host");
        for (usize k = 0; k < source.layouts.size(); ++k) {
            Type* t = source.layouts[k];
            const StructDef& s = *t->sd;
            Hasher h;
            h.field(str(t)).add_u64(t->size).add_u64(t->align).add_u64(s.dsize).add_u64(s.nvsize);
            h.add_u64(s.fields.size());
            for (const Field& m : s.fields) {
                h.field(interner().name(m.name)).field(str(m.ty)).add_u64(m.offset).add_u64(m.ty->size);
                h.add_u64(m.bit_width | m.bit_offset << 8 | m.bit_group << 16 | m.zero_size << 24);
            }
            h.add_u64(s.bases.size());
            for (const BaseSpec& b : s.bases) h.field(str(b.ty)).add_u64(b.offset).add_u64(b.is_virtual);
            h.add_u64(s.vbases.size());
            for (const VBase& b : s.vbases) h.field(str(b.ty)).add_u64(b.offset).add_u64(b.ptr_offset);
            h.add_u64(s.vtable.size());
            for (Func* f : s.vtable) h.add_u64(f ? u64(f->id) + 1 : 0);
            if (!link.revision) layouts.push_back(h.finish());
            else if (layouts[k] != h.finish())
                EditInput::restart((str(t) + ": class layout changed; rebuild the live host").c_str());
        }
        usize cursor = 0;
        sort(source.bodies, [](const auto& a, const auto& b) {
            return a.begin != b.begin ? a.begin < b.begin : a.fn->id < b.fn->id;
        });
        for (usize k = 0, next; k < source.bodies.size(); k = next) {
            auto [f, begin, end] = source.bodies[k];
            next = k + 1;
            while (next < source.bodies.size() && source.bodies[next].begin < end) ++next;
            // A header may supply an overload to a caller outside the
            // selection. Its name only nominates a possible consumer. The
            // checked body determines whether the binding actually changed.
            if (!consumers.contains(f) && !selected(begin)) {
                if (imported.empty()) continue;
                usize i = begin;
                while (i < end && !(source.tokens[i].kind == Tok::Ident && imported.contains(source.tokens[i].sym))) ++i;
                if (i == end) continue;
            }
            if (f == prog.main || interner().name(f->name) == "main" || source.tokens[begin].kind != Tok::LBrace
                || source.tokens[end - 1].kind != Tok::RBrace) continue;
            // One token span can define several template specializations.
            // Give each its own gate, but admit the span only if *all* its
            // instances are ordinary runtime functions with fixed signatures.
            bool group = instance(f);
            bool local = false;
            for (usize j = k; j < next; ++j) {
                auto [g, a, b] = source.bodies[j];
                if (!g->body || g->link || g->runtime || g->implicit || g->always_inline
                    || (g->constexpr_kind >= 2 && (group || !source.pure.contains(g)))) local = true;
                if (j != k && !group) {
                    if (a <= begin || b >= end || !g->cls || !g->cls->sd || !g->cls->sd->is_closure
                        || instance(g) || g->constexpr_kind >= 2) local = true;
                    continue;
                }
                if (a != begin || b != end || instance(g) != group || g->written_auto || g->is_ctor || g->method == S_dtor
                    || (g->cls && g->cls->sd && (g->cls->sd->is_closure || g->cls->sd->local_class))
                    || usize(g->id) >= prog.funcs.size() || prog.funcs[g->id] != g
                    || (j != k && source.bodies[j - 1].fn == g)) local = true;
            }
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
            usize owner = definitions.size();
            bodies.push_back(body.finish());
            definitions.push_back(f);
            // A closure can survive a swap. Freeze its body and capture
            // layout, but regenerate its code with its enclosing definition:
            // it may have folded a local constant from the enclosing scope.
            for (usize j = k + 1; j < next; ++j) {
                auto [g, a, b] = source.bodies[j];
                if (group) {
                    definitions.push_back(g);
                    bodies.push_back(body.finish());
                    continue;
                }
                tokens(a, b, outside);
                outside.add_u64(g->cls->size).add_u64(g->cls->align);
                for (const Field& field : g->cls->sd->fields)
                    outside.field(interner().name(field.name)).field(str(field.ty)).add_u64(field.offset);
                closures.emplace_back(owner, definitions.size());
                definitions.push_back(g);
                bodies.push_back({});
            }
            cursor = end;
        }
        tokens(cursor, source.tokens.size(), outside);
        UnorderedMap<Func*, usize> slots;
        for (usize k = 0; k < definitions.size(); ++k) slots[definitions[k]] = k;
        for (usize k = source.prefix.size(); k < prog.funcs.size(); ++k) {
            Func* f = prog.funcs[k];
            outside.field(signature(f)).field(str(f->ty->base)).add_u64(f->const_method | (f->ref_qual << 1));
            if (!f->body || f->runtime) continue;
            f->number_locals();
            BoundBody bound{prog, globals};
            for (Var* v : f->locals)
                bound.h.add_u64(v->ty->word()).add_u64(v->ty->size).add_u64(v->ty->align).add_u64(v->in_return_slot);
            bound.stmt(f->body);
            if (auto it = slots.find(f); it != slots.end()) {
                Hash128& body = bodies[it->second];
                body = bound.h.add_u64(body.lo).add_u64(body.hi).finish();
            } else {
                Hash128 frozen = bound.h.finish();
                outside.add_u64(frozen.lo).add_u64(frozen.hi);
            }
        }
        for (Func* f : definitions) outside.add_u64(u64(f->id));
        // A C++ function pointer is an ordinal in FTLC, not a native address.
        // Reject changes to the dispatch mapping, even at constant cardinality.
        outside.add_u64(prog.fn_by_id.size());
        for (Func* f : prog.fn_by_id) outside.add_u64(u64(f->id));
        for (Var* v : prog.globals) {
            outside.field(interner().name(v->name)).add_u64(v->ty->size).add_u64(v->tls | v->ty->align << 1);
            if (v->id >= 0) continue; // Already present at the checkpoint.
            if (auto it = source.constants.find(v); it != source.constants.end() && initializers.contains(it->second.begin)) {
                outside.add_u64(~u64{1});
                continue;
            }
            StringView bytes(reinterpret_cast<const char*>(v->cdata().data()), v->cdata().size());
            if (auto it = source.literals.find(v); it != source.literals.end()) {
                Hash128 h = hash128(bytes);
                source.observations.push_back({it->second, nullptr, EditBodies::ImageLo, i64(h.lo)});
                source.observations.push_back({it->second, nullptr, EditBodies::ImageHi, i64(h.hi)});
            } else {
                // A revision must never silently read an older initializer
                // from the host, including one holding a relocated pointer.
                outside.field(bytes).add_u64(v->crelocs().size());
                for (const auto& r : v->crelocs()) {
                    outside.add_u64(r.offset).add_u64(r.addend);
                    if (r.target) outside.field(interner().name(r.target->name));
                    else outside.field((*prog.strings)[r.string_index]);
                }
            }
        }
        declarations = outside.finish();
        Vec<u8> dirty(bodies.size());
        if (!link.revision) {
            if (bodies.empty()) EditInput::restart("no editable bodies or consumers in the selected input");
            if (bodies.size() > 1u << 21) fatal("--live: too many live definitions");
        } else {
            if (index[3] != prog.funcs.size() || index[4] != prog.globals.size())
                EditInput::restart("set of functions or globals changed; rebuild the live host");
            if (index[0] != declarations.lo || index[1] != declarations.hi || bodies.size() != index[2])
                EditInput::restart("declaration or unsupported function body changed; rebuild the live host");
            for (usize k = 0; k < bodies.size(); ++k)
                dirty[k] = index[5 + k * 3] != bodies[k].lo || index[6 + k * 3] != bodies[k].hi;
        }
        dependencies(prog, dirty);
        if (link.revision) {
            patch(dirty, opts);
            if (source.capture_folds) carried = std::move(dirty);
        }
        opts.live_symbols = &symbols;
    }

    void patch(const Vec<u8>& dirty, IR::LowerOptions& opts) {
        for (auto [owner, child] : closures)
            if (dirty[owner] && !dirty[child] && index[7 + child * 3]) changed.push_back(definitions[child]);
        for (usize k = 0; k < bodies.size(); ++k) {
            if (!dirty[k]) continue;
            if (!index[7 + k * 3]) {
                if (source.pure.contains(definitions[k])) continue; // No runtime entry, only observed values.
                EditInput::restart("function was not linked into the live host");
            }
            changed.push_back(definitions[k]);
        }
        opts.patch = &changed;
        opts.resident = &resident;
        opts.live_literals = &source.literals;
        opts.call_scan = false;
        opts.reached = nullptr;
    }

    // A second checkpoint keeps the typed program. Follow runtime reads
    // back through simple arithmetic, but never through a layout, a template
    // argument or a fold for which the operands were discarded.
    Vec<EditBodies::FoldPlan> folds;
    struct RuntimeReads {
        const EditBodies* source;
        EditBodies::FoldPlan* plan;
        Vec<Pair<Expr*, Var*>>* numbers = nullptr;
        UnorderedSet<Expr*> found;
        UnorderedMap<Expr*, Var*> initializers;
        UnorderedMap<Var*, Vec<Expr*>> copies;
        void visit(Stmt* s) {
            if (!s) return;
            // The parser can keep the initializer *and* substitute copies
            // of its result elsewhere, including in discarded branches.
            if (s->kind == StmtKind::Decl && s->var && (s->var->const_init || s->var->const_agg || (!numbers && s->var->is_const))) {
                if (numbers && s->var->const_agg && s->expr && s->expr->kind == ExprKind::Assign
                    && s->expr->b->kind == ExprKind::Var) {
                    Var* g = s->expr->b->var;
                    auto it = source->images.find(g);
                    if (it != source->images.end() && it->second.local == s->var
                        && !source->evaluated.contains(g) && !source->evaluated.contains(s->var))
                        visit(it->second.init, false, g);
                }
                if (s->var->const_init && s->expr && s->expr->kind == ExprKind::Assign) initializers[s->expr->b] = s->var;
                return;
            }
            if (s->kind != StmtKind::Case) visit(s->expr);
            visit(s->step_expr());
            visit(s->init);
            visit(s->body);
            visit(s->else_stmt());
            for (Stmt* c : s->clist()) visit(c);
        }
        void visit(Expr* e, bool operand = false, Var* image = nullptr) {
            for (; e; e = e->a) {
                if (numbers && e->kind == ExprKind::Float) {
                    if (source->float_literals.contains(e)) numbers->emplace_back(e, image);
                    return;
                }
                if (e->kind == ExprKind::Int) {
                    if (numbers) return;
                    if (plan && !operand) plan->outputs.emplace_back(e, e->ival);
                    if (!found.insert(e).second) return;
                    if (!plan) return;
                    if (e->var) copies[e->var].push_back(e);
                    if (auto it = source->folds.find(e); it != source->folds.end()) {
                        visit(it->second->a, true);
                        visit(it->second->b, true);
                        plan->order.emplace_back(e, it->second);
                    }
                    return;
                }
                if (e->kind != ExprKind::Call) {
                    visit(e->b, false, image);
                    visit(e->third(), false, image);
                    if (!image) visit(e->body_stmt());
                }
                for (Expr* a : e->cargs()) visit(a, false, image);
            }
        }
    };

    // An edit may change decimal digits and the position of the dot, but
    // must still be a single float token with the same two neighbours.
    static usize float_length(StringView text) {
        usize dot = text.find_first_not_of("0123456789");
        if (dot == StringView::npos || text[dot] != '.') return 0;
        usize n = text.find_first_not_of("0123456789", dot + 1);
        if (n == StringView::npos || n < 2 || n > 32 || text[n] != 'f') return 0;
        return n + 1;
    }

    void retain_leaves(Program& prog) {
        if (files.empty()) return;
        UnorderedMap<u32, usize> mentions;
        for (const auto& [q, v] : values)
            if (q[0] == EditBodies::Constant) mentions[prog.globals[q[1]]->name] = 0;
        if (!mentions.empty())
            for (const Token& t : source.tokens)
                if (t.kind == Tok::Ident)
                    if (auto i = mentions.find(t.sym); i != mentions.end()) ++i->second;
        for (File& input : files) {
            input.lines.push_back(0);
            for (usize i = 0; i < input.text.size(); ++i)
                if (input.text[i] == '\n') input.lines.push_back(i + 1);
        }
        UnorderedMap<Func*, usize> slots;
        for (usize j = 0; j < definitions.size(); ++j) slots[definitions[j]] = j;
        UnorderedMap<Func*, EditBodies::Body> spans;
        for (auto body : source.bodies) {
            auto [f, begin, end] = body;
            if (!slots.contains(f)) continue;
            spans[f] = body;
            // T(2.5f) can be a float in one instance and an already folded
            // integer in another. The surviving float is not the only user.
            if (f->constexpr_kind == 1 && !instance(f) && !source.float_literals.empty()) {
                Vec<Pair<Expr*, Var*>> numbers;
                RuntimeReads reads{&source, nullptr, &numbers};
                reads.visit(f->body);
                for (auto [e, image] : numbers) {
                    usize k = source.float_literals.at(e);
                    if (k <= begin || k >= end) continue;
                    const Token& t = source.tokens[k];
                    const char* file;
                    u32 line;
                    if (t.kind != Tok::FloatLit || t.suffix != SufFloat || t.line != e->loc.line || t.col != e->loc.col
                        || f64(f32(t.fval)) != std::abs(e->fval) || !t.col || source.columns.contains(t.line)
                        || !diag_line_file(t.line, &file, &line) || !watched.contains(file) || !line) continue;
                    File& input = files[watched.at(file)];
                    if (!input.main || input.macros.contains(line) || line > input.lines.size()) continue;
                    usize at = input.lines[line - 1] + t.col - 1;
                    StringView text(input.text);
                    if (!at || at >= text.size() || StringView(" \t\n(<>=+-*/!,?:{[").find(text[at - 1]) == StringView::npos) continue;
                    usize n = float_length(text.substr(at));
                    if (!n || at + n >= text.size() || StringView(" \t\n\r,;:)]}+-*/<>=!?&|").find(text[at + n]) == StringView::npos) continue;
                    input.leaves.push_back({at, at + n, slots.at(f), t.loc(), false, e, image});
                }
            }
            if (!source.pure.contains(f) || f->ty->base->kind != TypeKind::Int || end < begin + 5
                || source.tokens[begin + 1].kind != Tok::KwReturn || source.tokens[end - 2].kind != Tok::Semi
                || any_of(f->params, [](Var* v) { return !v->name || v->ty->kind != TypeKind::Int; })) continue;
            const Token& t = source.tokens[begin + 2];
            const Token& semi = source.tokens[end - 2];
            const char* file;
            u32 line;
            if (t.line != semi.line || semi.col <= t.col || !t.col || !diag_line_file(t.line, &file, &line)
                || !watched.contains(file) || !line) continue;
            File& input = files[watched.at(file)];
            const auto& lines = input.lines;
            if (!input.macros.empty() || line > lines.size()) continue;
            usize at = lines[line - 1] + t.col - 1, stop = lines[line - 1] + semi.col - 1;
            StringView text(input.text);
            if (stop >= text.size() || text[stop] != ';' || !at || (text[at - 1] != ' ' && text[at - 1] != '\t')) continue;
            StringView expr = text.substr(at, stop - at);
            const Token& ret = source.tokens[begin + 1];
            if (ret.line != t.line || !ret.col || ret.col + 6 >= t.col || expr.contains('\n')
                || expr.contains('#') || expr.contains("/*") || expr.contains('\\')) continue;
            usize from = lines[line - 1] + ret.col - 1;
            if (text.substr(from, 6) != "return" || text.find_first_not_of(" \t", from + 6) != at) continue;
            // Builtins such as __COUNTER__ can have effects on tokens
            // beyond the edited span. Require the unexpanded expression
            // to account for every parsed token in its original column.
            LexResult raw;
            lex_plugin_support(expr, raw.tokens, raw.strings);
            if (raw.tokens.size() != end - begin - 4) continue;
            bool direct = true;
            for (usize j = 0; j < raw.tokens.size(); ++j) {
                const Token& a = raw.tokens[j];
                const Token& b = source.tokens[begin + 2 + j];
                if (b.line != t.line || a.col + t.col - 1 != b.col || a.kind != b.kind
                    || (a.kind == Tok::Ident && a.sym != b.sym)
                    || (a.kind == Tok::IntLit && (a.ival != b.ival || a.suffix != b.suffix))) direct = false;
            }
            if (!direct) continue;
            // A shifted column on the rest of this line might be observable.
            StringView tail = text.substr(stop + 1, text.find('\n', stop) - stop - 1);
            if (tail.find_first_not_of(" \t}\r") != StringView::npos) continue;
            input.leaves.push_back({at, stop, slots.at(f), t.loc(), true});
        }
        folds.resize(definitions.size());
        UnorderedMap<Func*, RuntimeReads> runtime;
        auto connect = [&](Value& v, const Vec<EditBodies::Read>& reads, bool global) {
            for (auto [f, e] : reads) {
                if (!f || !spans.contains(f) || !e || e->kind != ExprKind::Int
                    || u64(e->ival) != v.bits || e->ty->kind != TypeKind::Int) return false;
                // A global can feed a scalar definition, which is evaluated
                // before runtime folds. A folded call feeding another call
                // instead needs the full frontend to establish its order.
                bool scalar = source.pure.contains(f);
                if (scalar ? !global : f->constexpr_kind != 1) return false;
                auto [it, added] = runtime.try_emplace(f);
                auto& r = it->second;
                if (added) {
                    r.source = &source;
                    r.plan = scalar ? nullptr : &folds[slots.at(f)];
                    r.visit(f->body);
                }
                if (!r.found.contains(e)) {
                    if (scalar || !r.initializers.contains(e)) return false;
                    Var* a = r.initializers.at(e);
                    if (a->global || a->addr_taken || a->written || a->ty->kind != TypeKind::Int || !a->name
                        || (a->ty->cv & Type::cv_volatile)) return false;
                    auto& copies = r.copies[a];
                    auto span = spans.at(f);
                    usize n = 0;
                    for (usize j = span.begin; j < span.end; ++j)
                        n += source.tokens[j].kind == Tok::Ident && source.tokens[j].sym == a->name;
                    if (copies.empty() || n != 1 + copies.size()) return false;
                    for (Expr* copy : copies) {
                        if (copy->ival != e->ival || copy->ty->kind != TypeKind::Int) return false;
                        v.targets.push_back(copy);
                    }
                }
                v.targets.push_back(e);
            }
            return true;
        };
        for (auto& [q, v] : values) {
            if (any_of(v.users, [](u64 edge) { return !(edge >> 32); })) continue;
            if (q[0] >> 8) {
                if (!connect(v, v.reads, false)) v.targets.clear();
                continue;
            }
            if (q[0] != EditBodies::Constant) continue;
            Var* g = prog.globals[q[1]];
            auto& [begin, end, reads] = source.constants.at(g);
            const Token& t = source.tokens[begin];
            if (end != begin + 1 || t.kind != Tok::IntLit || t.suffix || t.ival != g->const_value
                || g->ty->kind != TypeKind::Int || g->ty->bitw || mentions[g->name] != 1 + reads.size()) continue;
            const char* file;
            u32 line;
            if (!diag_line_file(t.line, &file, &line) || !watched.contains(file) || !line || !t.col) continue;
            File& input = files[watched.at(file)];
            const auto& lines = input.lines;
            if (!input.macros.empty() || line > lines.size()) continue;
            // Only a direct, standalone decimal initializer. Match the
            // physical bytes as well as the expanded token; a macro argument
            // could also have been pasted or stringified in another context.
            usize at = lines[line - 1] + t.col - 1;
            StringView text(input.text);
            usize stop = text.find('\n', lines[line - 1]);
            StringView ln = text.substr(lines[line - 1], stop - lines[line - 1]);
            usize start = ln.find_first_not_of(" \t");
            if (start == StringView::npos || at >= text.size()) continue;
            ln.remove_prefix(start);
            if (ln.starts_with("inline ")) ln.remove_prefix(7);
            String decl = "constexpr int " + String(interner().name(g->name)) + " = ";
            String number = std::to_string(t.ival);
            if (ln != decl + number + ";" || !text.substr(at).starts_with(number + ";")) continue;
            if (connect(v, reads, true)) input.leaves.push_back({at, at + number.size(), usize(q[1]), t.loc(), false});
        }
        for (File& input : files) {
            auto& leaves = input.leaves;
            sort(leaves, [](const Leaf& a, const Leaf& b) { return a.begin < b.begin; });
            // The same argument can occur twice in the lowered expression
            // tree. Keep identical visits once. Leave ambiguous spans in
            // the immutable text, without disqualifying the rest of the file.
            usize kept = 0;
            for (usize i = 0, next; i < leaves.size(); i = next) {
                const Leaf& a = leaves[i];
                usize end = a.end;
                bool unique = true;
                for (next = i + 1; next < leaves.size() && leaves[next].begin < end; ++next) {
                    const Leaf& b = leaves[next];
                    end = std::max(end, b.end);
                    if (!a.number || a.number != b.number || a.index != b.index || a.image != b.image
                        || a.begin != b.begin || a.end != b.end) unique = false;
                }
                if (unique) leaves[kept++] = a;
            }
            leaves.resize(kept);
        }
    }

    bool replay(Program& prog, IR::LowerOptions& opts) {
        Vec<u8> dirty(bodies.size());
        Vec<Func*> affected;
        auto replace = [&](const Value& old, i64 result) {
            if (old.bits == u64(result)) return true;
            if (old.targets.empty()) return false;
            for (u64 edge : old.users) {
                usize slot = (edge >> 32) - 1;
                if (!dirty[slot] && source.pure.contains(definitions[slot])) affected.push_back(definitions[slot]);
                dirty[slot] = 1;
            }
            for (Expr* e : old.targets) e->ival = result;
            return true;
        };
        Vec<usize> runtime;
        UnorderedSet<Var*> images;
        for (const File& input : files) {
            if (!input.signature.empty() && Track::stat_sig(input.path.c_str(), false) == input.signature) continue;
            String contents = read_source(input.path.c_str());
            if (contents == input.text) continue;
            StringView fresh(contents), saved(input.text);
            usize cursor = 0;
            for (auto [begin, end, k, loc, function, number, image] : input.leaves) {
                if (begin < cursor || !fresh.starts_with(saved.substr(cursor, begin - cursor))) return false;
                fresh.remove_prefix(begin - cursor);
                usize stop = number ? float_length(fresh) : fresh.find(';');
                if (!stop || stop == StringView::npos) return false;
                StringView expression = fresh.substr(0, stop);
                fresh.remove_prefix(stop);
                cursor = end;
                if (expression == saved.substr(begin, end - begin)) continue;
                if (number) {
                    LexResult raw;
                    lex_plugin_support(expression, raw.tokens, raw.strings);
                    if (raw.tokens.size() != 1 || raw.tokens[0].kind != Tok::FloatLit || raw.tokens[0].suffix != SufFloat) return false;
                    f64 value = f64(f32(raw.tokens[0].fval));
                    // The parser folds unary minus into the node, even for
                    // -0.f. The source span contains only the magnitude.
                    if (std::signbit(number->fval)) value = -value;
                    if (number->fval == value) continue;
                    if (image && images.insert(image).second) {
                        auto original = image->cdata();
                        if (!EditBodies::reimage(image, source.images.at(image)) || original != image->cdata()) return false;
                    }
                    number->fval = value;
                    runtime.push_back(k);
                    continue;
                }
                i64 value = 0;
                if (!EditBodies::refold(expression, loc, function ? definitions[k] : nullptr, value)) return false;
                if (function) {
                    dirty[k] = 1;
                    affected.push_back(definitions[k]);
                } else if (index[global_start + k] || !replace(values.at(Query{EditBodies::Constant, k}), value)) return false;
            }
            if (fresh != saved.substr(cursor)) return false;
        }
        // Follow callee -> scalar parent -> observed call. One evaluation
        // suffices for all consumers with the same mode and arguments.
        UnorderedSet<Func*> seen;
        for (usize j = 0; j < affected.size(); ++j) {
            Func* f = affected[j];
            if (!seen.insert(f).second) continue;
            if (auto i = source.callers.find(f); i != source.callers.end())
                for (Func* parent : i->second) if (source.pure.contains(parent)) affected.push_back(parent);
        }
        Vec<EditBodies::Observation> calls;
        Vec<const Value*> old;
        if (!affected.empty()) {
            for (const auto& [q, v] : values) {
                if (!(q[0] >> 8)) continue;
                Func* f = prog.funcs[(q[0] >> 8) - 1];
                if (!seen.contains(f)) continue;
                EditBodies::Observation use{nullptr, f, u8(q[0]), 0};
                std::copy_n(q.begin() + 1, 4, use.args);
                calls.push_back(use);
                old.push_back(&v);
            }
            if (!EditBodies::evaluate(calls)) return false;
            for (usize j = 0; j < calls.size(); ++j)
                if (!replace(*old[j], calls[j].result)) return false;
        }
        // Read both new operands before folding: two independent header
        // values may contribute to a single expression in the same save.
        if (!EditBodies::replay_folds(folds, dirty)) return false;
        for (Var* g : images)
            if (!EditBodies::reimage(g, source.images.at(g))) return false;
        for (usize k : runtime) dirty[k] = 1;
        // A folded result may match the most recent checkpoint but still
        // differ from the running host. Every module must stand alone.
        for (usize k = 0; k < carried.size(); ++k) dirty[k] |= carried[k];
        changed.clear();
        patch(dirty, opts);
        std::fprintf(stderr, "ftlc: live dependencies: retained typed program, replayed=%zu affected=%zu\n",
                     calls.size(), changed.size());
        return true;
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
                if (patch && source.literals.contains(prog.globals[g])) continue;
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
        usize end = index.size();
        index.push_back(0);
        index.push_back(layouts.size());
        for (auto h : layouts) index.push_back(h.lo), index.push_back(h.hi);
        for (const auto& [q, v] : values) {
            index.insert(index.end(), q.begin(), q.end());
            index.push_back(v.bits);
            index.push_back(v.users.size());
            for (u64 edge : v.users) index.push_back(edge);
        }
        index[end] = index.size() - end;
        write_all(fd, StringView(reinterpret_cast<const char*>(index.data()), index.size() * sizeof(u64)));
    }
};
}
