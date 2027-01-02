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
