// MIT License, see LICENSE
// Copyright (c) 2026 Rysana, Inc.

#pragma once
#include "front/ast.h"
#include "front/lexer.h"
#include "ir/passes.h"

namespace Ftl {

Program parse(LexResult& lx, usize user_start, bool cxx);

// The parser, not a brace scanner, identifies the editable definitions.
// Keep the expanded tokens before template parsing splits or rewrites them.
struct EditBodies {
    struct Body { Func* fn; usize begin, end; };
    usize first = SIZE_MAX;
    // A forward declaration can acquire a body in the focused file. Only
    // definitions that already exist at the checkpoint can be frozen.
    Vec<Func*> prefix;
    bool reuse_exceptions = false;
    Vec<Token> tokens;
    Vec<Body> bodies;
    Vec<Type*> layouts;
    Vec<Pair<usize, Func*>> defaults;
    UnorderedSet<usize> imports;

    // Only arithmetic, by-value calls have an identity independent of the
    // evaluator's temporary storage. Keep the exact bits, including -0.0.
    enum Site : u8 { Line, Column, ImageLo, ImageHi, Constant, Default };
    static constexpr u8 Failed = 0x80; // A negative constant-expression probe is also a dependency.
    struct Observation {
        Func* user;
        Func* callee; // Null for an observation specific to a source site.
        u8 mode;
        i64 result;
        i64 args[4] = {};
        Expr* folded = nullptr;
    };
    UnorderedSet<Func*> pure;
    UnorderedMap<Func*, Vec<Func*>> callers;
    UnorderedMap<Var*, Func*> literals;
    // Keep operand provenance only while constructing a typed checkpoint.
    bool capture_folds = false;
    UnorderedMap<Expr*, usize> float_literals;
    UnorderedSet<u32> columns;
    struct Image { Var* local; Expr* init; };
    UnorderedMap<Var*, Image> images;
    UnorderedSet<Var*> evaluated;
    static bool reimage(Var* g, Image image);
    UnorderedMap<Expr*, Expr*> folds;
    struct FoldPlan {
        Vec<Pair<Expr*, Expr*>> order;
        Vec<Pair<Expr*, i64>> outputs;
    };
    static bool replay_folds(const Vec<FoldPlan>& slots, Vec<u8>& dirty);
    struct Read { Func* user; Expr* value; };
    struct Initializer { usize begin, end; Vec<Read> reads; };
    UnorderedMap<Var*, Initializer> constants;
    Vec<Observation> observations;
    usize memo_hits = 0;
    void folded_call(usize start, Expr* call, Expr* result) {
        if (call->kind == ExprKind::Call && observations.size() == start + 1 && observations.back().callee == call->fn)
            observations.back().folded = result;
    }
    bool scalar_body(Func* f, const Stmt* body);
    bool scalar_expr(Func* f, const Expr* e);
    static bool refold(StringView expression, SrcLoc at, Func* f, i64& value);
    static bool evaluate(Vec<Observation>& calls);
};

struct ParseSetup {
    EditBodies* edit_bodies = nullptr;
    const Vec<u8>* main_lines = nullptr;
    const Vec<u8>* foreign_lines = nullptr;
    const Vec<Pair<u32, u32>>* line_reads = nullptr;
    const Vec<Pair<u32, u32>>* foreign_reads = nullptr;
    const Vec<Vec<u32>>* unit_reads = nullptr;
    const Vec<Vec<u32>>* exact_reads = nullptr;
    const Vec<Vec<u32>>* read_after = nullptr;
    const Vec<u8>* unit_langs = nullptr;
    usize c_lib_begin = 0, c_lib_end = 0;
    bool main_optional = false;
    bool syntax_only = false;
    bool native_object = false;
};
extern ParseSetup parse_setup;

void report_unused_functions(const Program& prog, const UnorderedSet<const Func*>& reached);
void report_inline_notes(const Program& prog, Vec<IR::InlineNote> notes);

void set_target_vector_bytes(int bytes);
extern int target_vector_bytes;
extern u64 target_isa_bits;
inline constexpr u64 isa_lowered = u64{1} << 63;
extern u64 (*target_attr_isa)(StringView spec);

}
