// MIT License, see LICENSE

#include "backend/backend.h"

namespace Ftl::Backend {

// All branches go through the ordinary image writer. A running program only
// publishes a data pointer. Its text, including the original bodies, is never
// writable. The gates use only ABI scratch registers and tail calls, so this
// works for FTLC's private aggregate calling convention too.
void LiveLink::link(LinkImage& img, IR::Module& m) {
    using enum RelocKind;
    if (img.code_size) code.assign(img.code, img.code + img.code_size);
    auto pos = [&] { return u32(code.size()); };
    auto bytes = [&](InitList<u8> b) { code.insert(code.end(), b.begin(), b.end()); };
    auto word = [&](u32 w) {
        for (u32 k = 0; k < 4; ++k) code.push_back(u8(w >> (k * 8)));
    };
    auto data = [&](RelocKind kind, i32 index, i64 off, u32 insn) {
        img.relocs.push_back({pos(), kind, false, index, off});
        word(insn);
    };
    auto initialize = [](IR::Global& g, const Vec<u64>& fields) {
        g.size = u32(fields.size() * 8);
        g.data.resize(g.size);
        std::memcpy(g.data.data(), fields.data(), g.size);
        g.zero = false;
    };
    if (!revision) {
        // The anchor returns its own address. All imports are offsets from
        // the beginning of this single text section, including under ASLR.
        anchor->text_pos = pos();
        if constexpr (target_is_x64) bytes({0x48, 0x8d, 0x05, 0xf9, 0xff, 0xff, 0xff, 0xc3});
        else word(0x10000000), word(0xd65f03c0); // adr x0, .; ret
        for (usize k = 0; k < slots.size(); ++k) {
            IR::Function* f = slots[k];
            if (!f || f->text_pos < 0) continue;
            i64 body = f->text_pos;
            f->text_pos = pos();
            if constexpr (target_is_x64) {
                bytes({0x4c, 0x8b, 0x1d}); // mov r11, [rip + state] (acquire)
                data(Rel32, state, 0, 0);
                bytes({0x4d, 0x85, 0xdb, 0x74, 15}); // no table: jump to original
                bytes({0x4d, 0x8b, 0x9b});
                word(u32(k * 8));
                bytes({0x4d, 0x85, 0xdb, 0x74, 3, 0x41, 0xff, 0xe3}); // if non-null, jmp r11
                bytes({0xe9});
                word(u32(body - pos() - 4));
            } else {
                data(A64AdrPage21, state, 0, 0x90000010);
                data(A64Lo12, state, 0, 0x91000210); // add x16, x16, :lo12:state
                word(0xc8dffe10); // ldar x16, [x16]
                word(k < 4096 ? 0xb4000090 : 0xb40000b0); // cbz x16, original
                // LDR scales its 12-bit offset by eight. Address the next
                // banks with ADD x16, x16, #(bank*8), lsl #12.
                if (k >= 4096) word(0x91400210 | u32(k >> 12) << 13);
                word(0xf9400210 | u32(k & 4095) << 10);
                word(0xb4000050); // cbz x16, original
                word(0xd61f0200); // br x16
                if (i64(pos()) - body > (1 << 27)) fatal("--live: gate outside branch range");
                word(0x14000000 | (u32(body - pos()) >> 2 & 0x3ffffff));
            }
        }
        initialize(m.globals[state], {0, session, slots.size(), u64(anchor->text_pos), pos()});
    } else {
        // A complete, base-relative revision: zero entries select the old
        // body. Even reverting every edit publishes a new, nonempty image.
        if (code.empty()) word(target_is_x64 ? 0xccccccc3 : 0xd65f03c0);
        img.revision = i32(m.globals.size());
        Vec<u64> fields{session, revision, slots.size(), 0, pos()};
        for (const IR::Function* f : slots) fields.push_back(f ? u64(f->text_pos + 1) : 0);
        const usize count = img.relocs.size();
        for (usize k = 0; k < count; ++k) {
            IR::Function* f = img.relocs[k].func;
            if (!f || f->text_pos >= 0) continue;
            auto it = imports.find(f);
            if (it == imports.end() || it->second < 0)
                fatal("--live: '{}' needs a new host build", f->name);
            f->text_pos = pos();
            i64 off = i64(fields.size() * 8);
            fields.push_back(u64(it->second));
            ++fields[3];
            if constexpr (target_is_x64) {
                bytes({0xff, 0x25}); // jmp [rip + import]
                data(Rel32, img.revision, off, 0);
            } else {
                data(A64AdrPage21, img.revision, off, 0x90000010);
                data(A64Lo12, img.revision, off, 0xf9400210);
                word(0xd61f0200);
            }
        }
        initialize(m.globals.emplace_back(), fields);
    }
    img.code = code.data();
    img.code_size = code.size();
}

}
