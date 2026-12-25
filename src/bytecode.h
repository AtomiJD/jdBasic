#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include "value.h"

enum class OpCode : uint8_t {
    // Constants & variables
    LOAD_CONST,         // u16 index into constant pool
    LOAD_VAR,           // u16 variable slot
    STORE_VAR,          // u16 variable slot
    LOAD_GLOBAL,        // u16 global name index
    STORE_GLOBAL,       // u16 global name index

    // Arithmetic
    ADD, SUB, MUL, DIV, IDIV, MOD_OP, POW, NEG,

    // Comparison
    CMP_EQ, CMP_NE, CMP_LT, CMP_GT, CMP_LE, CMP_GE,

    // Logical
    LOG_AND, LOG_OR, LOG_NOT,

    // Bitwise
    BIT_AND, BIT_OR, BIT_XOR, BIT_NOT, BIT_SHL, BIT_SHR,

    // IN operator
    OP_IN,

    // Control flow
    JUMP,               // i16 offset (relative)
    JUMP_IF_FALSE,      // i16 offset
    JUMP_IF_TRUE,       // i16 offset
    JUMP_IF_NOT_NONE,   // i16 offset - for ??, which asks about NONE and
                        // not about truth: 0 and "" are values, not absences
    JUMP_ABS,           // u32 absolute address

    // Functions
    CALL,               // u16 func_index, u8 argc
    CALL_NATIVE,        // u16 global native slot, u8 argc - compile-time-resolved native
    RETURN_VOID,
    RETURN_VAL,

    // I/O
    PRINT,
    PRINT_NL,
    PRINT_SPACE,
    INPUT_VAR,          // u16 variable slot

    // Stack manipulation
    POP,
    DUP,

    // Arrays / Maps
    MAKE_ARRAY,         // u16 count
    MAKE_MAP,           // u16 count (key-value pairs)
    INDEX_GET,
    INDEX_SET,

    // Objects
    GET_FIELD,          // u16 name index
    SET_FIELD,          // u16 name index

    // Type cast
    CAST,               // u8 target ValueType, CAST_SCALAR_ONLY bit: numbers and booleans only

    // String concat
    STR_CONCAT,

    // Loop control (patched at compile time)
    BREAK_LOOP,         // jump to loop end (patched)
    CONTINUE_LOOP_OP,   // jump to loop continue point (patched)

    // Exception handling
    SETUP_TRY,          // u16 catch_offset (relative from after operand)
    POP_TRY,            // remove current try handler
    THROW_OP,           // pop error message, trigger handler

    CALL_METHOD,        // u16 method_name_idx, u8 argc - call method on stack object
    STOP_OP,            // pause execution (resumable)
    MULTI_INDEX_SET,    // u8 count  - container[i1][i2]...[iN] = val  with vectorization
                        // stack layout (top → bottom): val, iN, ..., i2, i1, container
                        // When any i_k is an ARRAY, iterates in parallel
                        // (NumPy-style fancy indexing).
    HALT,               // natural end-of-chunk marker; sub-runs continue normally
    END_PROGRAM,        // user `END` statement - always halts the whole program,
                        // even when nested in event handlers / REPL run_code

    // ── Superinstructions (peephole-fused) ────────────────────
    // All fused ops keep the total byte width of the original sequence
    // so that existing jump offsets remain valid. Unused trailing bytes
    // are filled with NOP.
    MARK_CONST,                  // u16 var_name_idx - mark global as constant
    NOP,                         // no-op, 1 byte, used as padding

    // LOAD_VAR slot + LOAD_CONST idx + ADD/SUB/MUL (7 bytes total)
    // Fused layout: op(1) + slot(2) + const_idx(2) + NOP(1) + NOP(1)
    LOAD_VAR_ADD_CONST,          // u16 slot, u16 const_idx
    LOAD_VAR_SUB_CONST,          // u16 slot, u16 const_idx
    LOAD_VAR_MUL_CONST,          // u16 slot, u16 const_idx

    // LOAD_VAR slot + LOAD_CONST idx + CMP_* (7 bytes total)
    LOAD_VAR_CMP_LT_CONST,       // u16 slot, u16 const_idx
    LOAD_VAR_CMP_GT_CONST,       // u16 slot, u16 const_idx
    LOAD_VAR_CMP_LE_CONST,       // u16 slot, u16 const_idx
    LOAD_VAR_CMP_GE_CONST,       // u16 slot, u16 const_idx
    LOAD_VAR_CMP_EQ_CONST,       // u16 slot, u16 const_idx
    LOAD_VAR_CMP_NE_CONST,       // u16 slot, u16 const_idx

    // LOAD_VAR slot + RETURN_VAL (4 bytes total)
    // Fused layout: op(1) + slot(2) + NOP(1)
    LOAD_VAR_RETURN,             // u16 slot

    // STATIC local variables (per-FuncProto persistent slots).
    // Storage hangs off Chunk::static_values/static_inited so it survives
    // across calls and is shared across recursion. Cross-module dispatch
    // resolves to the same FuncProto, so the slot is identity-stable.
    LOAD_STATIC,                 // u16 slot - push static_values[slot]
    STORE_STATIC,                // u16 slot - pop into static_values[slot]
    // Guard for lazy init: if static_inited[slot] is set, jump by i16
    // offset (skip past the init block). Otherwise set the guard FIRST
    // (so a recursive call during init terminates against the default
    // slot value, not infinite recursion) and fall through.
    MAYBE_INIT_STATIC,           // u16 slot, i16 offset

    // FOR EACH iterator step. Pops (state, iter) from the stack top.
    // - ARRAY iter: integer-indexed; on exit pops, jumps; on continue
    //   pushes (state+1, iter[state]).
    // - STRING iter: same shape, byte-indexed, single-char STRINGs.
    // - INT64 iter that's a registered channel handle: blocks on
    //   CHAN.RECV, EOF → jump; else pushes (state, value) - state is
    //   unchanged for channels.
    // - Anything else: jump immediately (zero iterations) to keep
    //   parity with the prior LEN=0 behaviour.
    FOREACH_NEXT,                // i16 exit_offset

    // The value of a LAMBDA USE(...): the lambda's name and its captures,
    // gathered into an array marked as a closure.
    MAKE_CLOSURE,                // u16 count

    // TRY ... FINALLY without CATCH. ERR_HOLD pushes the error the handler
    // has just caught as a map (code, line, file, msg, stack); ERR_PASS_ON
    // pops what ERR_HOLD pushed, or NONE when nothing was caught, and raises
    // that error again unchanged.
    ERR_HOLD,
    ERR_PASS_ON,

    // A text variable never holds NONE. NONE_TO_TEXT turns NONE on top of
    // the stack into the empty text and leaves any other value;
    // VAR_NONE_TO_TEXT does the same to the local in a slot.
    NONE_TO_TEXT,
    VAR_NONE_TO_TEXT,            // u16 slot

    // Not an opcode: the number of opcodes above it. A new opcode goes
    // before this line; the p-code verifier's table of stack effects
    // refuses to compile until the new opcode has its entry.
    OPCODE_COUNT
};

// Flag in the CAST operand: cast numbers and booleans, pass any other value through.
constexpr uint8_t CAST_SCALAR_ONLY = 0x80;
// Flag in the CAST operand: cast a date, pass any other value through.
constexpr uint8_t CAST_DATE_ONLY = 0x40;
// Flag in the CAST operand: NONE is refused, as for a variable declared AS MAP.
constexpr uint8_t CAST_REFUSE_NONE = 0x20;
// Flag in the CAST operand: a channel marker is refused, as for a variable declared AS STRING.
constexpr uint8_t CAST_REFUSE_MARKER = 0x10;
// Target of a CAST that only refuses: the value itself is left as it is.
constexpr uint8_t CAST_KEEP = 0x00;
// Target of a CAST into a variable declared AS INTEGER: a floating-point
// number inside the 64-bit range drops its fraction (toward zero), one
// outside it raises "Integer overflow"; any other value is left as it is.
constexpr uint8_t CAST_TRUNC_INT = 0x0D;
// Both refuse flags together with a number kind (not CAST_KEEP) in the low
// bits: NONE is refused as for a variable declared as that kind, a
// floating-point number outside the 64-bit range is refused for a
// whole-number kind, and the value itself is left as it is.
constexpr uint8_t CAST_REFUSE_NUMBER = CAST_REFUSE_NONE | CAST_REFUSE_MARKER;

struct Chunk {
    std::vector<uint8_t> code;
    std::vector<Value> constants;
    // Slot -> name. The names live packed end to end in one buffer with an
    // offset per slot, not a std::string per slot. Measured on the board: the
    // text of every name in a whole library came to 625 bytes while the string
    // headers around them came to 5.3 KB, so the cost was the per-slot
    // container and not the characters. Offsets are four bytes instead of the
    // twenty-four a std::string header takes there.
    std::string name_blob;
    std::vector<uint32_t> name_offsets;

    // Bit 31 of an offset marks a name that contains a '.'. Whether it does
    // is settled when the name is added, and STORE_GLOBAL asks on every
    // single store to decide between a plain global and an object field -
    // so it is answered once here instead of by scanning the characters
    // each time. A name blob never comes near two gigabytes.
    static constexpr uint32_t kDottedName = 0x80000000u;

    size_t name_count() const { return name_offsets.size(); }

    // Valid until the next add_var_name - the blob may move when it grows.
    // Nothing holds one across a compile step; at runtime the chunk is fixed.
    const char* name_at(size_t slot) const {
        if (slot >= name_offsets.size()) return "";
        return name_blob.c_str() + (name_offsets[slot] & ~kDottedName);
    }

    bool name_is_dotted(size_t slot) const {
        return slot < name_offsets.size() && (name_offsets[slot] & kDottedName) != 0;
    }
    // Source line per bytecode offset, kept as one entry per line change
    // rather than one int per byte. A statement is several bytes of code and
    // one line, so the table collapses to roughly a pair per statement. The
    // dense form was four times the code by construction, and on the RP2350
    // it measured 45% of everything a loaded program never gives back.
    struct LineEntry {
        uint32_t offset;
        int32_t  line;
    };
    std::vector<LineEntry> line_table;
    std::string source_file;                 // originating source file path (for debugger)

    // The file each stretch of code came from, one entry per change. An
    // IMPORT puts the module's top-level code into the importing chunk with
    // the module's own line numbers; code before the first entry, and every
    // chunk without imports, belongs to source_file.
    struct FileSpan {
        uint32_t    offset;
        std::string file;
    };
    std::vector<FileSpan> file_spans;

    // Per-chunk inline cache for CALL dispatch. Each entry packs a 32-bit
    // generation counter (high) and a 32-bit resolved user-function index
    // (low). The generation counter lets us invalidate the cache lazily when
    // func_map changes (no need to walk every chunk on reload).
    //
    //   bits 63..32: vm.func_map_generation at the time of caching
    //   bits 31..0 : int32_t (>= 0 = user func idx, -1 = cached-as-native,
    //                         -2 = unresolved / indirect call)
    //
    // Indexed by constants[] index. Grows on first CALL at a given name.
    mutable std::vector<uint64_t> call_cache;

    // Per-chunk inline cache for global-variable dispatch. Same 64-bit
    // encoding (generation in high bits, resolved global slot in low bits).
    // Indexed by var_names[] index. Grows on first LOAD_GLOBAL/STORE_GLOBAL
    // at a given name. Invalidated on VM reset/restore_state via the same
    // generation counter used for CALL caches.
    mutable std::vector<uint64_t> global_cache;

    // Per-chunk inline cache for UDT method dispatch. A method name alone does
    // not identify the target - the receiver's type does - so the entry also
    // records the __TYPE__ string object it was resolved against and is only
    // trusted for a receiver carrying that very object. Every instance of a
    // type shares it, because the generated constructor loads it from one
    // constant. Indexed by constants[] index, same generation rule as above.
    struct MethodCacheEntry {
        uint32_t gen = 0;
        int32_t func_idx = -1;
        const void* type_obj = nullptr;
    };
    mutable std::vector<MethodCacheEntry> method_cache;

    // STATIC local variables: per-FuncProto persistent storage. Sized at
    // compile time, slot indexes baked into LOAD_STATIC/STORE_STATIC bytes.
    // Init guard is mutated on first execution of MAYBE_INIT_STATIC, hence
    // mutable (CallFrame::chunk is `const Chunk*`).
    mutable std::vector<Value>   static_values;
    mutable std::vector<uint8_t> static_inited;

#ifdef JDB_MCU
    // Nothing is appended to a chunk once it is compiled, so the room the
    // vectors kept while doubling is dead weight for the rest of the run. On
    // the RP2350 it measured 22% of everything a loaded program keeps, and
    // there the trade is worth a copy at load time. The inline caches and the
    // STATIC storage are left alone: those do grow, at runtime.
    void shrink() {
        code.shrink_to_fit();
        line_table.shrink_to_fit();
        file_spans.shrink_to_fit();
        constants.shrink_to_fit();
        name_blob.shrink_to_fit();
        name_offsets.shrink_to_fit();
    }
#else
    void shrink() {}
#endif

    // Note that the bytes about to be appended belong to `line`. Only a
    // change starts a new entry, so a run of bytes from one statement costs
    // nothing beyond the first.
    void note_line(int line) {
        if (line_table.empty() || line_table.back().line != line)
            line_table.push_back({ static_cast<uint32_t>(code.size()), line });
    }

    // The source line an offset came from, 0 when there is nothing to say.
    int line_at(size_t ip) const {
        if (line_table.empty() || ip >= code.size()) return 0;
        size_t lo = 0, hi = line_table.size();
        while (lo + 1 < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (line_table[mid].offset <= ip) lo = mid; else hi = mid;
        }
        return line_table[lo].line;
    }

    // Note that the bytes about to be appended come from `file`. A note that
    // no code followed is overwritten by the next one at the same offset.
    void note_file(const std::string& file) {
        const uint32_t at = static_cast<uint32_t>(code.size());
        if (!file_spans.empty() && file_spans.back().offset == at) {
            file_spans.back().file = file;
            return;
        }
        const std::string& cur = file_spans.empty() ? source_file : file_spans.back().file;
        if (cur != file) file_spans.push_back({ at, file });
    }

    // The source file an offset came from.
    const std::string& file_at(size_t ip) const {
        if (file_spans.empty() || ip < file_spans[0].offset) return source_file;
        size_t lo = 0, hi = file_spans.size();
        while (lo + 1 < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (file_spans[mid].offset <= ip) lo = mid; else hi = mid;
        }
        return file_spans[lo].file;
    }

    // The first offset belonging to `line` of `file`, or code.size() when
    // that line emitted no code. Entries are the transitions, so the first
    // match is the opcode boundary a debugger wants to land on. A file change
    // onto the same line number starts no line entry, only a file span.
    size_t first_ip_of_line(int line, const std::string& file) const {
        if (line <= 0) return code.size();
        size_t best = code.size();
        for (const auto& e : line_table)
            if (e.line == line && file_at(e.offset) == file) { best = e.offset; break; }
        for (const auto& s : file_spans)
            if (s.offset < best && s.file == file && line_at(s.offset) == line) { best = s.offset; break; }
        return best;
    }

    // Emit helpers
    size_t emit(OpCode op, int line) {
        size_t pos = code.size();
        note_line(line);
        code.push_back(static_cast<uint8_t>(op));
        return pos;
    }

    size_t emit_u8(uint8_t val, int line) {
        size_t pos = code.size();
        note_line(line);
        code.push_back(val);
        return pos;
    }

    size_t emit_u16(uint16_t val, int line) {
        size_t pos = code.size();
        note_line(line);
        code.push_back(val & 0xFF);
        code.push_back((val >> 8) & 0xFF);
        return pos;
    }

    size_t emit_i16(int16_t val, int line) {
        return emit_u16(static_cast<uint16_t>(val), line);
    }

    uint16_t read_u16(size_t offset) const {
        return code[offset] | (code[offset + 1] << 8);
    }

    void patch_u16(size_t offset, uint16_t val) {
        code[offset] = val & 0xFF;
        code[offset + 1] = (val >> 8) & 0xFF;
    }

    void patch_i16(size_t offset, int16_t val) {
        patch_u16(offset, static_cast<uint16_t>(val));
    }

    // A scalar or string equal to one already in the pool shares its slot.
    uint16_t add_constant(Value v) {
        bool scalar = v.type <= ValueType::FLOAT64;
        if (scalar || v.type == ValueType::STRING) {
            for (size_t i = 0; i < constants.size(); i++) {
                const Value& c = constants[i];
                if (c.type != v.type || c.subtype != v.subtype) continue;
                if (scalar ? c.i64 == v.i64
                           : c.as_string()->data == v.as_string()->data)
                    return static_cast<uint16_t>(i);
            }
        }
        // Constant indexes are 16-bit operands.
        if (constants.size() >= 0xFFFF)
            throw std::runtime_error("too large to compile: more than 65535 constants in one function");
        constants.push_back(std::move(v));
        return static_cast<uint16_t>(constants.size() - 1);
    }

    uint16_t add_var_name(const std::string& name) {
        for (size_t i = 0; i < name_offsets.size(); i++) {
            if (name == name_at(static_cast<uint16_t>(i))) return static_cast<uint16_t>(i);
        }
        // Name slots are 16-bit operands.
        if (name_offsets.size() >= 0xFFFF)
            throw std::runtime_error("too large to compile: more than 65535 names in one function");
        uint32_t off = static_cast<uint32_t>(name_blob.size());
        if (name.find('.') != std::string::npos) off |= kDottedName;
        name_offsets.push_back(off);
        name_blob.append(name);
        name_blob.push_back('\0');
        return static_cast<uint16_t>(name_offsets.size() - 1);
    }
};

// Returns the *total* byte width of an instruction (opcode + operands).
// Used by the compiler's peephole pass to walk the bytecode correctly.
inline int opcode_width(OpCode op) {
    switch (op) {
        // u16 operand
        case OpCode::VAR_NONE_TO_TEXT:
        case OpCode::LOAD_CONST:
        case OpCode::LOAD_VAR:
        case OpCode::STORE_VAR:
        case OpCode::LOAD_GLOBAL:
        case OpCode::STORE_GLOBAL:
        case OpCode::LOAD_STATIC:
        case OpCode::STORE_STATIC:
        case OpCode::INPUT_VAR:
        case OpCode::MAKE_ARRAY:
        case OpCode::MAKE_CLOSURE:
        case OpCode::MAKE_MAP:
        case OpCode::GET_FIELD:
        case OpCode::SET_FIELD:
        case OpCode::JUMP:
        case OpCode::JUMP_IF_FALSE:
        case OpCode::JUMP_IF_TRUE:
        case OpCode::JUMP_IF_NOT_NONE:
        case OpCode::JUMP_ABS:
        case OpCode::SETUP_TRY:
        case OpCode::MARK_CONST:
        case OpCode::BREAK_LOOP:
        case OpCode::CONTINUE_LOOP_OP:
        case OpCode::FOREACH_NEXT:
            return 3; // opcode + u16

        // u16 slot + i16 jump offset
        case OpCode::MAYBE_INIT_STATIC:
            return 5;

        // u16 + u8
        case OpCode::CALL:
        case OpCode::CALL_NATIVE:
        case OpCode::CALL_METHOD:
            return 4;

        // u8 operand
        case OpCode::CAST:                  // u8 target ValueType
        case OpCode::MULTI_INDEX_SET:       // u8 count - was missing → peephole
                                            // walked into the count byte and
                                            // corrupted the rest of the chunk
            return 2;

        // Fused: op + u16 slot + u16 const_idx + 2 NOP padding = 7
        case OpCode::LOAD_VAR_ADD_CONST:
        case OpCode::LOAD_VAR_SUB_CONST:
        case OpCode::LOAD_VAR_MUL_CONST:
        case OpCode::LOAD_VAR_CMP_LT_CONST:
        case OpCode::LOAD_VAR_CMP_GT_CONST:
        case OpCode::LOAD_VAR_CMP_LE_CONST:
        case OpCode::LOAD_VAR_CMP_GE_CONST:
        case OpCode::LOAD_VAR_CMP_EQ_CONST:
        case OpCode::LOAD_VAR_CMP_NE_CONST:
            return 7;

        // Fused: op + u16 slot + 1 NOP padding = 4
        case OpCode::LOAD_VAR_RETURN:
            return 4;

        // Everything else: single-byte opcode, no operands
        default:
            return 1;
    }
}

// Runs a peephole pass over a chunk: fuses common LOAD_VAR + LOAD_CONST + op
// sequences into single super-instructions. The replacement is in-place and
// keeps the original byte width (padding with NOP) so all jump offsets remain
// valid without recomputation.
inline void peephole_optimize(Chunk& chunk) {
    auto& code = chunk.code;
    const size_t n = code.size();
    if (n < 7) return;

    // 1. Collect all instruction starts so we never rewrite inside an operand.
    std::vector<bool> is_insn_start(n, false);
    // 2. Collect all jump targets so we never replace a sequence that a jump
    //    lands inside of (except at the starting byte).
    std::vector<bool> is_jump_target(n, false);

    size_t ip = 0;
    while (ip < n) {
        is_insn_start[ip] = true;
        OpCode op = (OpCode)code[ip];
        int w = opcode_width(op);

        // Jump targets
        if (op == OpCode::JUMP || op == OpCode::JUMP_IF_FALSE ||
            op == OpCode::JUMP_IF_TRUE || op == OpCode::JUMP_IF_NOT_NONE) {
            int16_t off = (int16_t)(code[ip + 1] | (code[ip + 2] << 8));
            size_t target = ip + 3 + off;
            if (target < n) is_jump_target[target] = true;
        } else if (op == OpCode::JUMP_ABS) {
            uint16_t addr = code[ip + 1] | (code[ip + 2] << 8);
            if (addr < n) is_jump_target[addr] = true;
        } else if (op == OpCode::SETUP_TRY) {
            uint16_t off = code[ip + 1] | (code[ip + 2] << 8);
            size_t target = ip + 3 + off;
            if (target < n) is_jump_target[target] = true;
        } else if (op == OpCode::MAYBE_INIT_STATIC) {
            // op(1) + slot(2) + i16 offset(2). Offset relative to ip+5.
            int16_t off = (int16_t)(code[ip + 3] | (code[ip + 4] << 8));
            size_t target = ip + 5 + off;
            if (target < n) is_jump_target[target] = true;
        } else if (op == OpCode::FOREACH_NEXT) {
            // op(1) + i16 offset(2). Offset relative to ip+3.
            int16_t off = (int16_t)(code[ip + 1] | (code[ip + 2] << 8));
            size_t target = ip + 3 + off;
            if (target < n) is_jump_target[target] = true;
        }
        ip += w;
        if (w <= 0) break; // safety
    }

    // Helper: true if no jump lands *within* [start+1, end)
    auto safe_range = [&](size_t start, size_t end) {
        for (size_t i = start + 1; i < end; i++)
            if (i < n && is_jump_target[i]) return false;
        return true;
    };

    // 3. Scan and rewrite.
    ip = 0;
    while (ip < n) {
        OpCode op = (OpCode)code[ip];

        // Pattern: LOAD_VAR(3) + LOAD_CONST(3) + ARITH/CMP(1) = 7 bytes
        if (op == OpCode::LOAD_VAR && ip + 7 <= n &&
            (OpCode)code[ip + 3] == OpCode::LOAD_CONST &&
            is_insn_start[ip + 3] && is_insn_start[ip + 6] &&
            safe_range(ip, ip + 7))
        {
            OpCode op3 = (OpCode)code[ip + 6];
            OpCode fused = OpCode::NOP;
            switch (op3) {
                case OpCode::ADD:    fused = OpCode::LOAD_VAR_ADD_CONST; break;
                case OpCode::SUB:    fused = OpCode::LOAD_VAR_SUB_CONST; break;
                case OpCode::MUL:    fused = OpCode::LOAD_VAR_MUL_CONST; break;
                case OpCode::CMP_LT: fused = OpCode::LOAD_VAR_CMP_LT_CONST; break;
                case OpCode::CMP_GT: fused = OpCode::LOAD_VAR_CMP_GT_CONST; break;
                case OpCode::CMP_LE: fused = OpCode::LOAD_VAR_CMP_LE_CONST; break;
                case OpCode::CMP_GE: fused = OpCode::LOAD_VAR_CMP_GE_CONST; break;
                case OpCode::CMP_EQ: fused = OpCode::LOAD_VAR_CMP_EQ_CONST; break;
                case OpCode::CMP_NE: fused = OpCode::LOAD_VAR_CMP_NE_CONST; break;
                default: break;
            }
            if (fused != OpCode::NOP) {
                // Layout before: LOAD_VAR, slot_lo, slot_hi, LOAD_CONST, idx_lo, idx_hi, OP3
                // Layout after:  FUSED,    slot_lo, slot_hi, idx_lo,     idx_hi,  NOP,    NOP
                code[ip + 0] = (uint8_t)fused;
                // slot bytes (ip+1, ip+2) are unchanged
                code[ip + 3] = code[ip + 4]; // idx_lo
                code[ip + 4] = code[ip + 5]; // idx_hi
                code[ip + 5] = (uint8_t)OpCode::NOP;
                code[ip + 6] = (uint8_t)OpCode::NOP;
                ip += 7;
                continue;
            }
        }

        // Pattern: LOAD_VAR(3) + RETURN_VAL(1) = 4 bytes
        if (op == OpCode::LOAD_VAR && ip + 4 <= n &&
            (OpCode)code[ip + 3] == OpCode::RETURN_VAL &&
            is_insn_start[ip + 3] &&
            safe_range(ip, ip + 4))
        {
            code[ip + 0] = (uint8_t)OpCode::LOAD_VAR_RETURN;
            // slot bytes unchanged
            code[ip + 3] = (uint8_t)OpCode::NOP;
            ip += 4;
            continue;
        }

        int w = opcode_width(op);
        if (w <= 0) break;
        ip += w;
    }
}

struct FuncProto {
    std::string name;
    int arity = 0;            // how many parameters there are
    // How many the caller has to supply. Trailing parameters with a
    // default make up the difference, and defaults[i] holds the value
    // for parameter i - the entries below min_arity are never read.
    int min_arity = 0;
    std::vector<Value> defaults;
    std::vector<std::string> param_names;
    Chunk chunk;
    bool is_sub = false;      // SUB vs FUNCTION
    bool is_async = false;    // ASYNC FUNC
    bool is_exported = false; // EXPORT FUNC/SUB - namespaced on IMPORT
};
