#include "netease_native.h"
#include "handles.h"
#include "media_probe_policy.h"
#include <tlhelp32.h>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <span>

namespace island {
namespace {

constexpr uint32_t kSecExec = 0x20000000u;
constexpr uint32_t kSecRead = 0x40000000u;
constexpr uint32_t kSecWrite = 0x80000000u;

constexpr std::string_view kRttiAudio(".?AVAudioPlayer@audio@@\0", 24);
constexpr std::string_view kRttiInfo1(".?AVAudioPlayInfo@player@@\0", 27);
constexpr std::string_view kRttiInfo2(".?AVAudioPlayInfo@plugin@@\0", 27);

bool userPointer(uint64_t p, size_t n) {
    return p >= 0x10000ull && n <= 0x0000800000000000ull && p <= 0x0000800000000000ull - n;
}

bool readU16(std::span<const uint8_t> b, size_t at, uint16_t& out) {
    if (at > b.size() || b.size() - at < 2) return false;
    std::memcpy(&out, b.data() + at, 2);
    return true;
}

bool readU32(std::span<const uint8_t> b, size_t at, uint32_t& out) {
    if (at > b.size() || b.size() - at < 4) return false;
    std::memcpy(&out, b.data() + at, 4);
    return true;
}

bool readU64(std::span<const uint8_t> b, size_t at, uint64_t& out) {
    if (at > b.size() || b.size() - at < 8) return false;
    std::memcpy(&out, b.data() + at, 8);
    return true;
}

bool readF64(std::span<const uint8_t> b, size_t at, double& out) {
    if (at > b.size() || b.size() - at < 8) return false;
    std::memcpy(&out, b.data() + at, 8);
    return true;
}

std::wstring queryProcessPath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return {};
    wchar_t buf[32768]{};
    DWORD len = ARRAYSIZE(buf);
    std::wstring out;
    if (QueryFullProcessImageNameW(h, 0, buf, &len) && len > 0) out.assign(buf, len);
    CloseHandle(h);
    return out;
}

NeteaseDllSignature buildDllSignature(DWORD pid, const std::filesystem::path& dllPath) {
    NeteaseDllSignature sig;
    sig.pid = static_cast<uint32_t>(pid);
    std::wstring norm = dllPath.wstring();
    for (auto& ch : norm) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    sig.dllPath = std::move(norm);
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!dllPath.empty() && GetFileAttributesExW(dllPath.c_str(), GetFileExInfoStandard, &fad)) {
        ULARGE_INTEGER sz{};
        sz.LowPart = fad.nFileSizeLow;
        sz.HighPart = fad.nFileSizeHigh;
        sig.fileSize = sz.QuadPart;
        ULARGE_INTEGER wt{};
        wt.LowPart = fad.ftLastWriteTime.dwLowDateTime;
        wt.HighPart = fad.ftLastWriteTime.dwHighDateTime;
        sig.lastWriteTimeTicks = static_cast<int64_t>(wt.QuadPart);
    }
    return sig;
}

// ---------- 轻量 x86/x64 指令解码器（与原版 iced_x86 数据流分析完全等价） ----------

enum class Reg : uint8_t {
    None = 0,
    RAX,
    RCX,
    RDX,
    RBX,
    RSP,
    RBP,
    RSI,
    RDI,
    R8,
    R9,
    R10,
    R11,
    R12,
    R13,
    R14,
    R15,
    XMM0,
    XMM1,
    XMM2,
    XMM3,
    XMM4,
    XMM5,
    XMM6,
    XMM7,
    XMM8,
    XMM9,
    XMM10,
    XMM11,
    XMM12,
    XMM13,
    XMM14,
    XMM15
};

Reg gpr(int idx) {
    return static_cast<Reg>(static_cast<int>(Reg::RAX) + (idx & 15));
}
Reg xmm(int idx) {
    return static_cast<Reg>(static_cast<int>(Reg::XMM0) + (idx & 15));
}

enum class Mnemonic : uint8_t {
    Other = 0,
    Ret,
    Push,
    Pop,
    Mov,
    Movsd,
    Movaps,
    Movapd,
    Movq,
    Subsd,
    Ucomisd,
    Comisd,
    Lea,
    Cmp,
    Add,
    Sub,
    And,
    Xor,
    Xorps,
    Xorpd,
    Call
};

enum class OpKind : uint8_t { None = 0, Reg, Mem, Imm, Branch };

struct DecodedInsn {
    Mnemonic mnem = Mnemonic::Other;
    OpKind op0 = OpKind::None, op1 = OpKind::None;
    Reg reg0 = Reg::None, reg1 = Reg::None;
    Reg memBase = Reg::None, memIndex = Reg::None;
    bool memFsGs = false;
    bool memIpRel = false;
    uint32_t memSize = 0;
    int64_t memDisp = 0;
    uint64_t ipRelAddr = 0;
    bool hasImm = false;
    int64_t imm = 0;
    uint64_t branchTarget = 0;
    size_t length = 0;
    bool valid = false;
};

struct ModRmDecoded {
    uint8_t reg = 0;
    uint8_t rm = 0;
    uint8_t mod = 0;
    bool isMem = false;
    Reg base = Reg::None;
    Reg index = Reg::None;
    bool ipRel = false;
    int64_t disp = 0;
    size_t consumed = 0;
    bool ok = false;
};

ModRmDecoded decodeModRm(std::span<const uint8_t> code, size_t pos, uint32_t bits, uint8_t rex) {
    ModRmDecoded r{};
    if (pos >= code.size()) return r;
    const uint8_t modrm = code[pos++];
    r.mod = (modrm >> 6) & 3;
    r.reg = ((modrm >> 3) & 7) | ((rex & 4) ? 8 : 0);
    r.rm = (modrm & 7) | ((rex & 1) ? 8 : 0);
    const uint8_t rmLow = modrm & 7;
    if (r.mod == 3) {
        r.isMem = false;
        r.consumed = 1;
        r.ok = true;
        return r;
    }
    r.isMem = true;
    size_t start = pos - 1;
    if (rmLow == 4) {
        if (pos >= code.size()) return r;
        const uint8_t sib = code[pos++];
        const uint8_t idxLow = (sib >> 3) & 7;
        const uint8_t baseLow = sib & 7;
        const uint8_t idx = idxLow | ((rex & 2) ? 8 : 0);
        const uint8_t base = baseLow | ((rex & 1) ? 8 : 0);
        if (idx != 4) r.index = gpr(idx);
        if (r.mod == 0 && baseLow == 5) {
            uint32_t d = 0;
            if (!readU32(code, pos, d)) return r;
            pos += 4;
            r.disp = (bits == 64) ? static_cast<int64_t>(static_cast<int32_t>(d)) : static_cast<int64_t>(d);
        } else {
            r.base = gpr(base);
        }
    } else if (r.mod == 0 && rmLow == 5) {
        uint32_t d = 0;
        if (!readU32(code, pos, d)) return r;
        pos += 4;
        if (bits == 64) {
            r.ipRel = true;
            r.disp = static_cast<int64_t>(static_cast<int32_t>(d));
        } else {
            r.disp = static_cast<int64_t>(d);
        }
    } else {
        r.base = gpr(r.rm);
    }
    if (r.mod == 1) {
        if (pos >= code.size()) return r;
        r.disp = static_cast<int8_t>(code[pos++]);
    } else if (r.mod == 2) {
        uint32_t d = 0;
        if (!readU32(code, pos, d)) return r;
        pos += 4;
        r.disp = static_cast<int64_t>(static_cast<int32_t>(d));
    }
    r.consumed = pos - start;
    r.ok = true;
    return r;
}

DecodedInsn decodeOne(std::span<const uint8_t> code, uint64_t ip, uint32_t bits) {
    DecodedInsn ins{};
    if (code.empty()) return ins;
    size_t p = 0;
    bool p66 = false, p67 = false, pF2 = false, pF3 = false;
    bool fsGs = false;
    uint8_t rex = 0;

    // 1. Legacy prefixes
    while (p < code.size() && p < 15) {
        uint8_t b = code[p];
        if (b == 0x66) {
            p66 = true;
            ++p;
        } else if (b == 0x67) {
            p67 = true;
            ++p;
        } else if (b == 0xF2) {
            pF2 = true;
            ++p;
        } else if (b == 0xF3) {
            pF3 = true;
            ++p;
        } else if (b == 0xF0 || b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E) {
            ++p;
        } else if (b == 0x64 || b == 0x65) {
            fsGs = true;
            ++p;
        } else
            break;
    }
    if (p >= code.size()) return ins;

    // 2. VEX / EVEX (仅准确计算长度，避免后续指令失步)
    if ((code[p] == 0xC5 || code[p] == 0xC4) && (bits == 64 || (p + 1 < code.size() && (code[p + 1] & 0xC0) == 0xC0))) {
        uint8_t map = 1;
        uint8_t vexByte = code[p++];
        if (vexByte == 0xC5) {
            if (p >= code.size()) return ins;
            ++p;
        } else {
            if (p + 2 > code.size()) return ins;
            map = code[p] & 0x1F;
            p += 2;
        }
        if (p >= code.size()) return ins;
        uint8_t op = code[p++];
        auto m = decodeModRm(code, p, bits, 0);
        if (!m.ok) return ins;
        p += m.consumed;
        if (map == 3 || op == 0xC2 || op == 0xC4 || op == 0xC5 || op == 0xC6 || op == 0x70 || op == 0x71 ||
            op == 0x72 || op == 0x73) {
            if (p >= code.size()) return ins;
            ++p;
        }
        ins.length = p;
        ins.valid = true;
        return ins;
    }

    // 3. REX prefix (x64)
    if (bits == 64 && (code[p] & 0xF0) == 0x40) {
        rex = code[p++];
        if (p >= code.size()) return ins;
    }
    const bool rexW = (rex & 8) != 0;
    const uint32_t opSize = rexW ? 8u : (p66 ? 2u : 4u);
    const uint32_t immSize = p66 && !rexW ? 2u : 4u;
    ins.memFsGs = fsGs;

    auto applyMem = [&](const ModRmDecoded& m, uint32_t sz, size_t totalLen) {
        ins.memBase = m.base;
        ins.memIndex = m.index;
        ins.memIpRel = m.ipRel;
        ins.memDisp = m.disp;
        ins.memSize = sz;
        if (m.ipRel) ins.ipRelAddr = static_cast<uint64_t>(static_cast<int64_t>(ip + totalLen) + m.disp);
    };

    const uint8_t op = code[p++];

    // Two-byte opcode 0F xx
    if (op == 0x0F) {
        if (p >= code.size()) return ins;
        const uint8_t op2 = code[p++];
        // 0F 38 xx / 0F 3A xx
        if (op2 == 0x38 || op2 == 0x3A) {
            if (p >= code.size()) return ins;
            ++p;
            auto m = decodeModRm(code, p, bits, rex);
            if (!m.ok) return ins;
            p += m.consumed;
            if (op2 == 0x3A) {
                if (p >= code.size()) return ins;
                ++p;
            }
            ins.length = p;
            ins.valid = true;
            return ins;
        }
        // Jcc rel32 (0F 80..8F)
        if (op2 >= 0x80 && op2 <= 0x8F) {
            if (p + 4 > code.size()) return ins;
            ins.length = p + 4;
            ins.valid = true;
            return ins;
        }
        // 0F 05 syscall, 0F 0B ud2, 0F 31 rdtsc, 0F A2 cpuid, 0F C8..CF bswap
        if (op2 == 0x05 || op2 == 0x0B || op2 == 0x31 || op2 == 0x77 || op2 == 0xA2 || op2 == 0xA0 || op2 == 0xA1 ||
            op2 == 0xA8 || op2 == 0xA9 || (op2 >= 0xC8 && op2 <= 0xCF)) {
            ins.length = p;
            ins.valid = true;
            return ins;
        }
        // ModRM instructions in 0F map
        auto m = decodeModRm(code, p, bits, rex);
        if (!m.ok) return ins;
        p += m.consumed;
        bool hasImm8 = (op2 == 0x70 || op2 == 0x71 || op2 == 0x72 || op2 == 0x73 || op2 == 0xA4 || op2 == 0xAC ||
                        op2 == 0xBA || op2 == 0xC2 || op2 == 0xC4 || op2 == 0xC5 || op2 == 0xC6);
        if (hasImm8) {
            if (p >= code.size()) return ins;
            ++p;
        }
        ins.length = p;
        ins.valid = true;

        // 识别核心 SSE/SSE2 浮点与数据移动指令
        if (pF2 && op2 == 0x10) { // movsd xmm, xmm/m64
            ins.mnem = Mnemonic::Movsd;
            ins.op0 = OpKind::Reg;
            ins.reg0 = xmm(m.reg);
            if (m.isMem) {
                ins.op1 = OpKind::Mem;
                applyMem(m, 8, p);
            } else {
                ins.op1 = OpKind::Reg;
                ins.reg1 = xmm(m.rm);
            }
        } else if (pF2 && op2 == 0x11) { // movsd xmm/m64, xmm
            ins.mnem = Mnemonic::Movsd;
            ins.op1 = OpKind::Reg;
            ins.reg1 = xmm(m.reg);
            if (m.isMem) {
                ins.op0 = OpKind::Mem;
                applyMem(m, 8, p);
            } else {
                ins.op0 = OpKind::Reg;
                ins.reg0 = xmm(m.rm);
            }
        } else if (pF2 && op2 == 0x5C) { // subsd xmm, xmm/m64
            ins.mnem = Mnemonic::Subsd;
            ins.op0 = OpKind::Reg;
            ins.reg0 = xmm(m.reg);
            if (m.isMem) {
                ins.op1 = OpKind::Mem;
                applyMem(m, 8, p);
            } else {
                ins.op1 = OpKind::Reg;
                ins.reg1 = xmm(m.rm);
            }
        } else if (p66 && (op2 == 0x2E || op2 == 0x2F)) { // ucomisd / comisd xmm, xmm/m64
            ins.mnem = (op2 == 0x2E) ? Mnemonic::Ucomisd : Mnemonic::Comisd;
            ins.op0 = OpKind::Reg;
            ins.reg0 = xmm(m.reg);
            if (m.isMem) {
                ins.op1 = OpKind::Mem;
                applyMem(m, 8, p);
            } else {
                ins.op1 = OpKind::Reg;
                ins.reg1 = xmm(m.rm);
            }
        } else if (!pF2 && !pF3 && (op2 == 0x28 || op2 == 0x29)) { // movaps / movapd
            ins.mnem = p66 ? Mnemonic::Movapd : Mnemonic::Movaps;
            if (op2 == 0x28) {
                ins.op0 = OpKind::Reg;
                ins.reg0 = xmm(m.reg);
                if (m.isMem) {
                    ins.op1 = OpKind::Mem;
                    applyMem(m, 16, p);
                } else {
                    ins.op1 = OpKind::Reg;
                    ins.reg1 = xmm(m.rm);
                }
            } else {
                ins.op1 = OpKind::Reg;
                ins.reg1 = xmm(m.reg);
                if (m.isMem) {
                    ins.op0 = OpKind::Mem;
                    applyMem(m, 16, p);
                } else {
                    ins.op0 = OpKind::Reg;
                    ins.reg0 = xmm(m.rm);
                }
            }
        } else if ((pF3 && op2 == 0x7E) || (p66 && op2 == 0xD6) || (p66 && (op2 == 0x6E || op2 == 0x7E))) { // movq
            ins.mnem = Mnemonic::Movq;
            if (op2 == 0x7E && pF3) {
                ins.op0 = OpKind::Reg;
                ins.reg0 = xmm(m.reg);
                if (m.isMem) {
                    ins.op1 = OpKind::Mem;
                    applyMem(m, 8, p);
                } else {
                    ins.op1 = OpKind::Reg;
                    ins.reg1 = xmm(m.rm);
                }
            } else if (op2 == 0xD6 && p66) {
                ins.op1 = OpKind::Reg;
                ins.reg1 = xmm(m.reg);
                if (m.isMem) {
                    ins.op0 = OpKind::Mem;
                    applyMem(m, 8, p);
                } else {
                    ins.op0 = OpKind::Reg;
                    ins.reg0 = xmm(m.rm);
                }
            } else if (op2 == 0x6E) {
                ins.op0 = OpKind::Reg;
                ins.reg0 = xmm(m.reg);
                if (m.isMem) {
                    ins.op1 = OpKind::Mem;
                    applyMem(m, rexW ? 8 : 4, p);
                } else {
                    ins.op1 = OpKind::Reg;
                    ins.reg1 = gpr(m.rm);
                }
            } else {
                ins.op1 = OpKind::Reg;
                ins.reg1 = xmm(m.reg);
                if (m.isMem) {
                    ins.op0 = OpKind::Mem;
                    applyMem(m, rexW ? 8 : 4, p);
                } else {
                    ins.op0 = OpKind::Reg;
                    ins.reg0 = gpr(m.rm);
                }
            }
        } else if (!pF2 && !pF3 && op2 == 0x57) { // xorps / xorpd
            ins.mnem = p66 ? Mnemonic::Xorpd : Mnemonic::Xorps;
            ins.op0 = OpKind::Reg;
            ins.reg0 = xmm(m.reg);
            if (m.isMem) {
                ins.op1 = OpKind::Mem;
                applyMem(m, 16, p);
            } else {
                ins.op1 = OpKind::Reg;
                ins.reg1 = xmm(m.rm);
            }
        }
        return ins;
    }

    // One-byte opcodes
    // RET
    if (op == 0xC3) {
        ins.mnem = Mnemonic::Ret;
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    if (op == 0xC2) {
        if (p + 2 > code.size()) return ins;
        ins.mnem = Mnemonic::Ret;
        ins.length = p + 2;
        ins.valid = true;
        return ins;
    }
    // PUSH r / POP r
    if (op >= 0x50 && op <= 0x57) {
        ins.mnem = Mnemonic::Push;
        ins.op0 = OpKind::Reg;
        ins.reg0 = gpr((op - 0x50) | ((rex & 1) ? 8 : 0));
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    if (op >= 0x58 && op <= 0x5F) {
        ins.mnem = Mnemonic::Pop;
        ins.op0 = OpKind::Reg;
        ins.reg0 = gpr((op - 0x58) | ((rex & 1) ? 8 : 0));
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // PUSH imm8 / imm32
    if (op == 0x6A) {
        if (p >= code.size()) return ins;
        ins.mnem = Mnemonic::Push;
        ins.op0 = OpKind::Imm;
        ins.hasImm = true;
        ins.imm = static_cast<int8_t>(code[p++]);
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    if (op == 0x68) {
        if (p + immSize > code.size()) return ins;
        uint32_t v = 0;
        if (immSize == 4)
            readU32(code, p, v);
        else {
            uint16_t w = 0;
            readU16(code, p, w);
            v = w;
        }
        p += immSize;
        ins.mnem = Mnemonic::Push;
        ins.op0 = OpKind::Imm;
        ins.hasImm = true;
        ins.imm = static_cast<int32_t>(v);
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // CALL rel32
    if (op == 0xE8) {
        uint32_t rel = 0;
        if (!readU32(code, p, rel)) return ins;
        p += 4;
        ins.mnem = Mnemonic::Call;
        ins.op0 = OpKind::Branch;
        ins.branchTarget = static_cast<uint64_t>(static_cast<int64_t>(ip + p) + static_cast<int32_t>(rel));
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // JMP rel32 / rel8 / Jcc rel8
    if (op == 0xE9) {
        if (p + 4 > code.size()) return ins;
        ins.length = p + 4;
        ins.valid = true;
        return ins;
    }
    if (op == 0xEB || (op >= 0x70 && op <= 0x7F) || (op >= 0xE0 && op <= 0xE3)) {
        if (p >= code.size()) return ins;
        ins.length = p + 1;
        ins.valid = true;
        return ins;
    }
    // Single-byte no-operand ops: NOP/XCHG EAX,r (90-97), CBW/CDQ (98-99), PUSHF/POPF (9C-9D), LEAVE (C9), INT3 (CC), etc.
    if ((op >= 0x90 && op <= 0x99) || op == 0x9B || op == 0x9C || op == 0x9D || op == 0x9E || op == 0x9F ||
        op == 0xA4 || op == 0xA5 || op == 0xA6 || op == 0xA7 || op == 0xAA || op == 0xAB || op == 0xAC || op == 0xAD ||
        op == 0xAE || op == 0xAF || op == 0xC9 || op == 0xCB || op == 0xCC || op == 0xCE || op == 0xCF || op == 0xF4 ||
        op == 0xF5 || op == 0xF8 || op == 0xF9 || op == 0xFA || op == 0xFB || op == 0xFC || op == 0xFD || op == 0x06 ||
        op == 0x07 || op == 0x0E || op == 0x16 || op == 0x17 || op == 0x1E || op == 0x1F) {
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // MOV r8, imm8 (B0..B7)
    if (op >= 0xB0 && op <= 0xB7) {
        if (p >= code.size()) return ins;
        ins.mnem = Mnemonic::Mov;
        ins.op0 = OpKind::Reg;
        ins.reg0 = gpr((op - 0xB0) | ((rex & 1) ? 8 : 0));
        ins.op1 = OpKind::Imm;
        ins.hasImm = true;
        ins.imm = code[p++];
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // MOV r, imm (B8..BF)
    if (op >= 0xB8 && op <= 0xBF) {
        size_t sz = rexW ? 8 : immSize;
        if (p + sz > code.size()) return ins;
        int64_t val = 0;
        if (sz == 8) {
            uint64_t v = 0;
            readU64(code, p, v);
            val = static_cast<int64_t>(v);
        } else if (sz == 4) {
            uint32_t v = 0;
            readU32(code, p, v);
            val = static_cast<int64_t>(v);
        } else {
            uint16_t v = 0;
            readU16(code, p, v);
            val = static_cast<int64_t>(v);
        }
        p += sz;
        ins.mnem = Mnemonic::Mov;
        ins.op0 = OpKind::Reg;
        ins.reg0 = gpr((op - 0xB8) | ((rex & 1) ? 8 : 0));
        ins.op1 = OpKind::Imm;
        ins.hasImm = true;
        ins.imm = val;
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // MOV AL/AX/EAX/RAX, moffs (A0..A3)
    if (op >= 0xA0 && op <= 0xA3) {
        size_t sz = (bits == 64 && !p67) ? 8 : 4;
        if (p + sz > code.size()) return ins;
        p += sz;
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // ALU AL, imm8 / EAX, imm32 (04/05, 0C/0D, 14/15, 1C/1D, 24/25, 2C/2D, 34/35, 3C/3D, A8/A9)
    if (op == 0x04 || op == 0x0C || op == 0x14 || op == 0x1C || op == 0x24 || op == 0x2C || op == 0x34 || op == 0x3C ||
        op == 0xA8 || op == 0xCD || op == 0xE4 || op == 0xE5 || op == 0xE6 || op == 0xE7) {
        if (p >= code.size()) return ins;
        p += 1;
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    if (op == 0x05 || op == 0x0D || op == 0x15 || op == 0x1D || op == 0x25 || op == 0x2D || op == 0x35 || op == 0x3D ||
        op == 0xA9) {
        if (p + immSize > code.size()) return ins;
        uint32_t v = 0;
        if (immSize == 4)
            readU32(code, p, v);
        else {
            uint16_t w = 0;
            readU16(code, p, w);
            v = w;
        }
        p += immSize;
        if (op == 0x05)
            ins.mnem = Mnemonic::Add;
        else if (op == 0x25)
            ins.mnem = Mnemonic::And;
        else if (op == 0x2D)
            ins.mnem = Mnemonic::Sub;
        else if (op == 0x35)
            ins.mnem = Mnemonic::Xor;
        else if (op == 0x3D)
            ins.mnem = Mnemonic::Cmp;
        ins.op0 = OpKind::Reg;
        ins.reg0 = Reg::RAX;
        ins.op1 = OpKind::Imm;
        ins.hasImm = true;
        ins.imm = static_cast<int32_t>(v);
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // ENTER iw, ib
    if (op == 0xC8) {
        if (p + 3 > code.size()) return ins;
        ins.length = p + 3;
        ins.valid = true;
        return ins;
    }

    // ModRM one-byte opcodes
    auto m = decodeModRm(code, p, bits, rex);
    if (!m.ok) return ins;
    p += m.consumed;

    // Group 1: 80, 81, 82, 83 (ALU r/m, imm)
    if (op == 0x80 || op == 0x81 || op == 0x82 || op == 0x83) {
        int64_t iv = 0;
        if (op == 0x81) {
            if (p + immSize > code.size()) return ins;
            if (immSize == 4) {
                uint32_t v = 0;
                readU32(code, p, v);
                iv = static_cast<int32_t>(v);
            } else {
                uint16_t v = 0;
                readU16(code, p, v);
                iv = static_cast<int16_t>(v);
            }
            p += immSize;
        } else {
            if (p >= code.size()) return ins;
            iv = static_cast<int8_t>(code[p++]);
        }
        const uint8_t sub = m.reg & 7;
        if (sub == 0)
            ins.mnem = Mnemonic::Add;
        else if (sub == 4)
            ins.mnem = Mnemonic::And;
        else if (sub == 5)
            ins.mnem = Mnemonic::Sub;
        else if (sub == 6)
            ins.mnem = Mnemonic::Xor;
        else if (sub == 7)
            ins.mnem = Mnemonic::Cmp;
        const uint32_t sz = (op == 0x80 || op == 0x82) ? 1u : opSize;
        if (m.isMem) {
            ins.op0 = OpKind::Mem;
            applyMem(m, sz, p);
        } else {
            ins.op0 = OpKind::Reg;
            ins.reg0 = gpr(m.rm);
        }
        ins.op1 = OpKind::Imm;
        ins.hasImm = true;
        ins.imm = iv;
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // MOV r/m, imm (C6 /0, C7 /0)
    if (op == 0xC6 || op == 0xC7) {
        size_t sz = (op == 0xC6) ? 1 : immSize;
        if (p + sz > code.size()) return ins;
        int64_t iv = 0;
        if (sz == 1)
            iv = static_cast<int8_t>(code[p]);
        else if (sz == 2) {
            uint16_t v = 0;
            readU16(code, p, v);
            iv = static_cast<int16_t>(v);
        } else {
            uint32_t v = 0;
            readU32(code, p, v);
            iv = static_cast<int32_t>(v);
        }
        p += sz;
        if ((m.reg & 7) == 0) {
            ins.mnem = Mnemonic::Mov;
            if (m.isMem) {
                ins.op0 = OpKind::Mem;
                applyMem(m, (op == 0xC6) ? 1u : opSize, p);
            } else {
                ins.op0 = OpKind::Reg;
                ins.reg0 = gpr(m.rm);
            }
            ins.op1 = OpKind::Imm;
            ins.hasImm = true;
            ins.imm = iv;
        }
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // MOV r/m, r (88, 89) / MOV r, r/m (8A, 8B) / LEA (8D)
    if (op == 0x88 || op == 0x89 || op == 0x8A || op == 0x8B || op == 0x8D) {
        ins.mnem = (op == 0x8D) ? Mnemonic::Lea : Mnemonic::Mov;
        uint32_t sz = (op == 0x88 || op == 0x8A) ? 1u : opSize;
        if (op == 0x88 || op == 0x89) {
            if (m.isMem) {
                ins.op0 = OpKind::Mem;
                applyMem(m, sz, p);
            } else {
                ins.op0 = OpKind::Reg;
                ins.reg0 = gpr(m.rm);
            }
            ins.op1 = OpKind::Reg;
            ins.reg1 = gpr(m.reg);
        } else {
            ins.op0 = OpKind::Reg;
            ins.reg0 = gpr(m.reg);
            if (m.isMem) {
                ins.op1 = OpKind::Mem;
                applyMem(m, sz, p);
            } else {
                ins.op1 = OpKind::Reg;
                ins.reg1 = gpr(m.rm);
            }
        }
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // ALU r/m, r and r, r/m: ADD (00..03), AND (20..23), SUB (28..2B), XOR (30..33), CMP (38..3B)
    if ((op <= 0x03) || (op >= 0x20 && op <= 0x23) || (op >= 0x28 && op <= 0x2B) || (op >= 0x30 && op <= 0x33) ||
        (op >= 0x38 && op <= 0x3B)) {
        if (op <= 0x03)
            ins.mnem = Mnemonic::Add;
        else if (op <= 0x23)
            ins.mnem = Mnemonic::And;
        else if (op <= 0x2B)
            ins.mnem = Mnemonic::Sub;
        else if (op <= 0x33)
            ins.mnem = Mnemonic::Xor;
        else
            ins.mnem = Mnemonic::Cmp;
        uint32_t sz = (op & 1) ? opSize : 1u;
        if ((op & 2) == 0) {
            if (m.isMem) {
                ins.op0 = OpKind::Mem;
                applyMem(m, sz, p);
            } else {
                ins.op0 = OpKind::Reg;
                ins.reg0 = gpr(m.rm);
            }
            ins.op1 = OpKind::Reg;
            ins.reg1 = gpr(m.reg);
        } else {
            ins.op0 = OpKind::Reg;
            ins.reg0 = gpr(m.reg);
            if (m.isMem) {
                ins.op1 = OpKind::Mem;
                applyMem(m, sz, p);
            } else {
                ins.op1 = OpKind::Reg;
                ins.reg1 = gpr(m.rm);
            }
        }
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // F6 / F7 (TEST r/m, imm has imm; NOT/NEG/MUL/DIV no imm)
    if (op == 0xF6 || op == 0xF7) {
        if ((m.reg & 7) == 0 || (m.reg & 7) == 1) {
            size_t sz = (op == 0xF6) ? 1 : immSize;
            if (p + sz > code.size()) return ins;
            p += sz;
        }
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // IMUL r, r/m, imm8 (6B) / imm32 (69)
    if (op == 0x6B || op == 0xC0 || op == 0xC1) {
        if (p >= code.size()) return ins;
        p += 1;
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    if (op == 0x69) {
        if (p + immSize > code.size()) return ins;
        p += immSize;
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // FF /6 PUSH r/m, FF /2 CALL r/m
    if (op == 0xFF) {
        const uint8_t sub = m.reg & 7;
        if (sub == 6) {
            ins.mnem = Mnemonic::Push;
            if (m.isMem) {
                ins.op0 = OpKind::Mem;
                applyMem(m, bits / 8, p);
            } else {
                ins.op0 = OpKind::Reg;
                ins.reg0 = gpr(m.rm);
            }
        } else if (sub == 2) {
            ins.mnem = Mnemonic::Call;
        }
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // 8F /0 POP r/m
    if (op == 0x8F && (m.reg & 7) == 0) {
        ins.mnem = Mnemonic::Pop;
        if (m.isMem) {
            ins.op0 = OpKind::Mem;
            applyMem(m, bits / 8, p);
        } else {
            ins.op0 = OpKind::Reg;
            ins.reg0 = gpr(m.rm);
        }
        ins.length = p;
        ins.valid = true;
        return ins;
    }
    // 其余 ModRM 单字节指令（08..1B, 63 movsxd, 84..87 test/xchg, 8C/8E, D0..D3, D8..DF x87, FE）
    ins.length = p;
    ins.valid = true;
    return ins;
}

// ---------- PE/RTTI 解析与有界指令数据流追踪 ----------

struct Section {
    size_t rva = 0;
    size_t virtualSize = 0;
    size_t raw = 0;
    size_t rawSize = 0;
    uint32_t flags = 0;
    bool contains(size_t a, size_t n) const { return a >= rva && n <= virtualSize && a - rva <= virtualSize - n; }
};

struct Layout {
    size_t audio = 0;
    size_t info = 0;
    size_t secondary = 0;
    size_t secondaryOffset = 0;
    size_t state = 0;
    std::vector<size_t> idFields;
    size_t position = 0;
    size_t buffered = 0;
    size_t duration = 0;
    bool operator==(const Layout& o) const = default;
};

struct Vtable {
    size_t rva = 0;
    size_t offset = 0;
    std::vector<size_t> methods;
};

enum class Origin : uint8_t { This, Member, Stack, Global, Constant, Position, Buffered };
struct Val {
    Origin origin;
    int64_t val;
};

struct Analysis {
    std::set<size_t> states;
    std::set<size_t> fields;
    std::set<size_t> calls;
    std::set<std::pair<Origin, size_t>> stores;
    std::set<size_t> remaining;
};

struct Image {
    std::vector<uint8_t> file;
    uint64_t base = 0;
    uint32_t bits = 0;
    size_t size = 0;
    uint32_t timestamp = 0;
    std::vector<Section> sections;
    std::vector<std::pair<size_t, size_t>> functions;

    size_t ptr() const { return bits / 8; }

    bool word(std::span<const uint8_t> b, size_t at, uint64_t& out) const {
        if (bits == 64) return readU64(b, at, out);
        uint32_t v = 0;
        if (!readU32(b, at, v)) return false;
        out = v;
        return true;
    }

    const Section* section(size_t rva, size_t n) const {
        for (const auto& s : sections) {
            if (s.contains(rva, n)) return &s;
        }
        return nullptr;
    }

    bool executable(size_t rva, size_t n) const {
        auto* s = section(rva, n);
        return s && (s->flags & kSecExec) != 0;
    }

    bool writable(size_t rva, size_t n) const {
        auto* s = section(rva, n);
        return s && (s->flags & kSecWrite) != 0 && (s->flags & kSecExec) == 0;
    }

    std::optional<std::span<const uint8_t>> at(size_t rva, size_t n) const {
        auto* s = section(rva, n);
        if (!s) return std::nullopt;
        size_t d = rva - s->rva;
        if (d > s->rawSize || s->rawSize - d < n) return std::nullopt;
        if (s->raw + d + n > file.size()) return std::nullopt;
        return std::span<const uint8_t>(file.data() + s->raw + d, n);
    }

    std::optional<size_t> rvaOf(uint64_t addr) const {
        if (addr < base) return std::nullopt;
        uint64_t r = addr - base;
        if (r > size) return std::nullopt;
        if (!section(static_cast<size_t>(r), 1)) return std::nullopt;
        return static_cast<size_t>(r);
    }

    static std::optional<Image> parse(std::vector<uint8_t> data) {
        std::span<const uint8_t> f(data);
        if (f.size() < 0x40 || f[0] != 'M' || f[1] != 'Z') return std::nullopt;
        uint32_t pe = 0;
        if (!readU32(f, 0x3c, pe)) return std::nullopt;
        if (pe > f.size() || f.size() - pe < 26) return std::nullopt;
        if (f[pe] != 'P' || f[pe + 1] != 'E' || f[pe + 2] != 0 || f[pe + 3] != 0) return std::nullopt;
        uint16_t machine = 0, magic = 0, count = 0, optional = 0;
        if (!readU16(f, pe + 4, machine) || !readU16(f, pe + 6, count) || !readU16(f, pe + 20, optional) ||
            !readU16(f, pe + 24, magic))
            return std::nullopt;
        uint32_t bits = 0, minimum = 0;
        if (machine == 0x8664 && magic == 0x20b) {
            bits = 64;
            minimum = 240;
        } else if (machine == 0x14c && magic == 0x10b) {
            bits = 32;
            minimum = 224;
        } else
            return std::nullopt;
        if (count == 0 || count > 96 || optional < minimum) return std::nullopt;
        uint32_t imgSize = 0, ts = 0;
        if (!readU32(f, pe + 8, ts) || !readU32(f, pe + 24 + 56, imgSize)) return std::nullopt;
        if (imgSize < 4096 || imgSize > 256u * 1024u * 1024u) return std::nullopt;
        uint64_t base = 0;
        if (bits == 64) {
            if (!readU64(f, pe + 24 + 24, base)) return std::nullopt;
        } else {
            uint32_t b32 = 0;
            if (!readU32(f, pe + 24 + 28, b32)) return std::nullopt;
            base = b32;
        }
        Image img;
        img.base = base;
        img.bits = bits;
        img.size = imgSize;
        img.timestamp = ts;
        for (uint16_t i = 0; i < count; ++i) {
            size_t off = static_cast<size_t>(pe) + 24 + optional + static_cast<size_t>(i) * 40;
            uint32_t vs = 0, rv = 0, rs = 0, rw = 0, fl = 0;
            if (!readU32(f, off + 8, vs) || !readU32(f, off + 12, rv) || !readU32(f, off + 16, rs) ||
                !readU32(f, off + 20, rw) || !readU32(f, off + 36, fl))
                return std::nullopt;
            Section s{rv, vs, rw, rs, fl};
            if (s.rva + s.virtualSize > img.size || s.raw + s.rawSize > f.size()) return std::nullopt;
            for (const auto& o : img.sections) {
                if (s.rva < o.rva + o.virtualSize && o.rva < s.rva + s.virtualSize) return std::nullopt;
            }
            img.sections.push_back(s);
        }
        img.file = std::move(data);
        if (bits == 64) {
            uint32_t table = 0, tsize = 0;
            if (!readU32(img.file, pe + 24 + 112 + 3 * 8, table) || !readU32(img.file, pe + 24 + 116 + 3 * 8, tsize))
                return std::nullopt;
            if (tsize > 8u * 1024u * 1024u || (tsize % 12) != 0) return std::nullopt;
            if (tsize > 0) {
                auto slice = img.at(table, tsize);
                if (!slice) return std::nullopt;
                for (size_t off = 0; off < slice->size(); off += 12) {
                    uint32_t st = 0, en = 0;
                    readU32(*slice, off, st);
                    readU32(*slice, off + 4, en);
                    if (st >= en || !img.executable(st, en - st)) return std::nullopt;
                    img.functions.emplace_back(st, en);
                }
                std::sort(img.functions.begin(), img.functions.end());
            }
        }
        return img;
    }

    std::vector<DecodedInsn> instructions(size_t rva) const {
        auto* s = section(rva, 1);
        if (!s || (s->flags & kSecExec) == 0 || rva >= s->rva + s->rawSize) return {};
        size_t limit = std::min<size_t>((s->rva + s->rawSize) - rva, 4096);
        size_t n = limit;
        if (!functions.empty()) {
            auto it = std::lower_bound(functions.begin(), functions.end(), std::make_pair(rva, size_t(0)));
            if (it != functions.end() && it->first == rva) {
                n = std::min(it->second - rva, limit);
            }
        }
        auto bytes = at(rva, n);
        if (!bytes) return {};
        std::vector<DecodedInsn> out;
        size_t off = 0;
        while (off < bytes->size() && out.size() < 1024) {
            auto ins = decodeOne(bytes->subspan(off), base + rva + off, bits);
            if (!ins.valid || ins.length == 0) break;
            bool isRet = (ins.mnem == Mnemonic::Ret);
            off += ins.length;
            out.push_back(ins);
            if (isRet) break;
        }
        return out;
    }

    std::vector<Vtable> vtables(std::string_view name) const {
        const size_t p = ptr();
        std::vector<size_t> descriptors;
        for (const auto& s : sections) {
            if ((s.flags & kSecRead) == 0 || s.rawSize < name.size()) continue;
            const uint8_t* ptrData = file.data() + s.raw;
            for (size_t i = 0; i + name.size() <= s.rawSize; ++i) {
                if (ptrData[i] == static_cast<uint8_t>(name[0]) &&
                    std::memcmp(ptrData + i, name.data(), name.size()) == 0 && i >= 2 * p) {
                    descriptors.push_back(s.rva + i - 2 * p);
                }
            }
        }
        if (descriptors.size() != 1) return {};
        const size_t td = descriptors[0];
        std::vector<std::pair<size_t, size_t>> locators;
        const size_t colSize = (bits == 64) ? 24 : 20;
        for (const auto& s : sections) {
            if ((s.flags & kSecRead) == 0 || (s.flags & (kSecWrite | kSecExec)) != 0 || s.rawSize < colSize) continue;
            std::span<const uint8_t> d(file.data() + s.raw, s.rawSize);
            for (size_t off = 0; off + colSize <= d.size(); off += 4) {
                uint32_t sig = 0, offset = 0, cdOff = 0, tdRef = 0, selfRef = 0;
                readU32(d, off, sig);
                readU32(d, off + 4, offset);
                readU32(d, off + 8, cdOff);
                readU32(d, off + 12, tdRef);
                bool valid = false;
                if (bits == 64) {
                    readU32(d, off + 20, selfRef);
                    valid = (sig == 1 && cdOff == 0 && tdRef == td && selfRef == s.rva + off);
                } else {
                    valid = (sig == 0 && cdOff == 0 && static_cast<uint64_t>(tdRef) == base + td);
                }
                if (valid && offset < 1024) locators.emplace_back(s.rva + off, offset);
            }
        }
        std::vector<Vtable> tables;
        for (auto [col, offset] : locators) {
            const uint64_t targetCol = base + col;
            for (const auto& s : sections) {
                if ((s.flags & kSecRead) == 0 || (s.flags & (kSecWrite | kSecExec)) != 0 || s.rawSize < p) continue;
                std::span<const uint8_t> d(file.data() + s.raw, s.rawSize);
                for (size_t off = 0; off + p <= d.size(); off += p) {
                    uint64_t w = 0;
                    if (!word(d, off, w) || w != targetCol) continue;
                    const size_t vrva = s.rva + off + p;
                    std::vector<size_t> methods;
                    for (size_t slot = 0; slot < 64; ++slot) {
                        auto slotBytes = at(vrva + slot * p, p);
                        if (!slotBytes) break;
                        uint64_t fnAddr = 0;
                        if (!word(*slotBytes, 0, fnAddr)) break;
                        auto fnRva = rvaOf(fnAddr);
                        if (!fnRva || !executable(*fnRva, 1)) break;
                        methods.push_back(*fnRva);
                    }
                    if (!methods.empty()) tables.push_back(Vtable{vrva, offset, std::move(methods)});
                }
            }
        }
        return tables;
    }

    Analysis analyze(const std::vector<DecodedInsn>& insns) const {
        Analysis a;
        std::map<Reg, Val> regs;
        std::map<int64_t, std::optional<Val>> stack;
        regs[Reg::RCX] = Val{Origin::This, 0};
        regs[Reg::RSP] = Val{Origin::Stack, 0};
        regs[Reg::XMM1] = Val{Origin::Position, 0};
        regs[Reg::XMM2] = Val{Origin::Buffered, 0};
        if (bits == 32) {
            stack[8] = Val{Origin::Position, 0};
            stack[16] = Val{Origin::Buffered, 0};
        }

        auto getReg = [&](Reg r) -> std::optional<Val> {
            auto it = regs.find(r);
            return it == regs.end() ? std::nullopt : std::optional<Val>(it->second);
        };
        auto setReg = [&](Reg r, std::optional<Val> v) {
            if (r == Reg::None) return;
            if (v)
                regs[r] = *v;
            else
                regs.erase(r);
        };
        auto addressOf = [&](const DecodedInsn& ins) -> std::optional<Val> {
            if (ins.memIndex != Reg::None || ins.memFsGs) return std::nullopt;
            if (ins.memIpRel) {
                auto r = rvaOf(ins.ipRelAddr);
                if (!r) return std::nullopt;
                return Val{Origin::Global, static_cast<int64_t>(*r)};
            }
            if (ins.memBase == Reg::None) {
                auto r = rvaOf(static_cast<uint64_t>(ins.memDisp));
                if (!r) return std::nullopt;
                return Val{Origin::Global, static_cast<int64_t>(*r)};
            }
            auto b = getReg(ins.memBase);
            if (!b) return std::nullopt;
            return Val{b->origin, b->val + ins.memDisp};
        };
        auto valueOf = [&](const DecodedInsn& ins, int opIdx) -> std::optional<Val> {
            const OpKind kind = (opIdx == 0) ? ins.op0 : ins.op1;
            const Reg reg = (opIdx == 0) ? ins.reg0 : ins.reg1;
            if (kind == OpKind::Reg) return getReg(reg);
            if (kind == OpKind::Mem) {
                auto addr = addressOf(ins);
                if (!addr) return std::nullopt;
                if (addr->origin == Origin::Stack) {
                    auto it = stack.find(addr->val);
                    return it == stack.end() ? std::nullopt : it->second;
                }
                if (addr->origin == Origin::This) return Val{Origin::Member, addr->val};
                return std::nullopt;
            }
            if (kind == OpKind::Imm && ins.hasImm) return Val{Origin::Constant, ins.imm};
            return std::nullopt;
        };
        auto writeOp = [&](const DecodedInsn& ins, int opIdx, std::optional<Val> v) {
            const OpKind kind = (opIdx == 0) ? ins.op0 : ins.op1;
            const Reg reg = (opIdx == 0) ? ins.reg0 : ins.reg1;
            if (kind == OpKind::Reg)
                setReg(reg, v);
            else if (kind == OpKind::Mem) {
                auto addr = addressOf(ins);
                if (addr && addr->origin == Origin::Stack) stack[addr->val] = v;
            }
        };

        std::set<std::pair<Origin, size_t>> compared;
        struct LoadInfo {
            Reg r = Reg::None;
            size_t field = 0;
            size_t at = 0;
        };
        std::optional<LoadInfo> lastLoad;

        for (size_t idx = 0; idx < insns.size(); ++idx) {
            const auto& i = insns[idx];
            if (i.mnem == Mnemonic::Cmp && i.op0 == OpKind::Mem && i.memSize == 4 && i.hasImm && i.imm == 1) {
                if (auto addr = addressOf(i);
                    addr && addr->origin == Origin::This && addr->val >= 1 && addr->val < 1024) {
                    a.states.insert(static_cast<size_t>(addr->val));
                }
            }
            if (i.mnem == Mnemonic::Cmp && i.op0 == OpKind::Reg && i.hasImm && i.imm == 1) {
                if (auto v = valueOf(i, 0); v && v->origin == Origin::Member && v->val >= 1 && v->val < 1024) {
                    a.states.insert(static_cast<size_t>(v->val));
                }
            }
            if (i.mnem == Mnemonic::Movsd && i.op0 == OpKind::Reg && i.op1 == OpKind::Mem) {
                if (auto addr = addressOf(i);
                    addr && addr->origin == Origin::This && addr->val >= 1 && addr->val < 1024) {
                    lastLoad = LoadInfo{i.reg0, static_cast<size_t>(addr->val), idx};
                } else {
                    lastLoad.reset();
                }
            }
            if (i.mnem == Mnemonic::Subsd && i.op0 == OpKind::Reg && lastLoad) {
                if (idx - lastLoad->at <= 3 && i.reg0 == lastLoad->r) {
                    a.remaining.insert(lastLoad->field);
                }
            }
            if ((i.mnem == Mnemonic::Ucomisd || i.mnem == Mnemonic::Comisd) && i.op1 == OpKind::Mem) {
                auto v = valueOf(i, 0);
                auto addr = addressOf(i);
                if (v && addr && addr->origin == Origin::Global &&
                    (v->origin == Origin::Position || v->origin == Origin::Buffered) && addr->val >= 0 &&
                    writable(static_cast<size_t>(addr->val), 8)) {
                    compared.emplace(v->origin, static_cast<size_t>(addr->val));
                }
            }
            if (i.mnem == Mnemonic::Movsd && i.op0 == OpKind::Mem) {
                auto v = valueOf(i, 1);
                auto addr = addressOf(i);
                if (v && addr && addr->origin == Origin::Global && addr->val >= 0 &&
                    compared.contains({v->origin, static_cast<size_t>(addr->val)})) {
                    a.stores.emplace(v->origin, static_cast<size_t>(addr->val));
                }
            }

            switch (i.mnem) {
            case Mnemonic::Push: {
                auto v = valueOf(i, 0);
                if (auto sp = getReg(Reg::RSP); sp && sp->origin == Origin::Stack) {
                    int64_t nextSp = sp->val - static_cast<int64_t>(ptr());
                    setReg(Reg::RSP, Val{Origin::Stack, nextSp});
                    stack[nextSp] = v;
                }
                break;
            }
            case Mnemonic::Pop: {
                if (auto sp = getReg(Reg::RSP); sp && sp->origin == Origin::Stack) {
                    auto it = stack.find(sp->val);
                    writeOp(i, 0, it == stack.end() ? std::nullopt : it->second);
                    setReg(Reg::RSP, Val{Origin::Stack, sp->val + static_cast<int64_t>(ptr())});
                }
                break;
            }
            case Mnemonic::Mov:
            case Mnemonic::Movsd:
            case Mnemonic::Movaps:
            case Mnemonic::Movapd:
            case Mnemonic::Movq:
                writeOp(i, 0, valueOf(i, 1));
                break;
            case Mnemonic::Lea: {
                auto v = addressOf(i);
                if (v && v->origin == Origin::This && v->val >= 1 && v->val < 1024) {
                    a.fields.insert(static_cast<size_t>(v->val));
                }
                writeOp(i, 0, v);
                break;
            }
            case Mnemonic::Add:
            case Mnemonic::Sub:
                if (i.op0 == OpKind::Reg) {
                    std::optional<Val> out;
                    if (auto cur = valueOf(i, 0); cur && i.hasImm) {
                        int64_t delta = (i.mnem == Mnemonic::Add) ? i.imm : -i.imm;
                        out = Val{cur->origin, cur->val + delta};
                    }
                    if (out && out->origin == Origin::This && out->val >= 1 && out->val < 1024) {
                        a.fields.insert(static_cast<size_t>(out->val));
                    }
                    writeOp(i, 0, out);
                }
                break;
            case Mnemonic::And:
                if (i.op0 == OpKind::Reg) {
                    std::optional<Val> out;
                    if (i.reg0 == Reg::RSP) out = Val{Origin::Stack, -0x100000};
                    writeOp(i, 0, out);
                }
                break;
            case Mnemonic::Call:
                if (i.op0 == OpKind::Branch) {
                    if (auto target = rvaOf(i.branchTarget)) a.calls.insert(*target);
                }
                setReg(Reg::RAX, std::nullopt);
                setReg(Reg::RCX, std::nullopt);
                setReg(Reg::RDX, std::nullopt);
                if (bits == 64) {
                    setReg(Reg::R8, std::nullopt);
                    setReg(Reg::R9, std::nullopt);
                    setReg(Reg::R10, std::nullopt);
                    setReg(Reg::R11, std::nullopt);
                }
                for (int n = 0; n < (bits == 64 ? 6 : 8); ++n)
                    setReg(xmm(n), std::nullopt);
                break;
            case Mnemonic::Xor:
            case Mnemonic::Xorps:
            case Mnemonic::Xorpd:
                writeOp(i, 0, std::nullopt);
                break;
            default:
                break;
            }
        }
        return a;
    }

    const Analysis* analysis(size_t rva, std::map<size_t, Analysis>& cache) const {
        auto it = cache.find(rva);
        if (it != cache.end()) return &it->second;
        auto insns = instructions(rva);
        if (insns.empty()) return nullptr;
        auto [inserted, _] = cache.emplace(rva, analyze(insns));
        return &inserted->second;
    }

    std::optional<Layout> discover(std::string* err = nullptr) const {
        auto audioTables = vtables(kRttiAudio);
        std::vector<Vtable> primAudio;
        for (auto& t : audioTables)
            if (t.offset == 0) primAudio.push_back(t);
        if (primAudio.size() != 1) {
            if (err) *err = "AudioPlayer RTTI missing or ambiguous";
            return std::nullopt;
        }
        const auto& audio = primAudio[0];
        std::map<size_t, Analysis> cache;
        std::set<size_t> states;
        for (size_t m : audio.methods) {
            if (auto* a = analysis(m, cache)) states.insert(a->states.begin(), a->states.end());
        }
        if (states.size() != 1) {
            if (err) *err = "AudioPlayer state member ambiguous (" + std::to_string(states.size()) + ")";
            return std::nullopt;
        }
        const size_t stateOff = *states.begin();

        size_t minMethod = *std::min_element(audio.methods.begin(), audio.methods.end());
        size_t maxMethod = *std::max_element(audio.methods.begin(), audio.methods.end());
        size_t low = (minMethod > 65536) ? (minMethod - 65536) : 0;
        size_t high = maxMethod + 65536;
        std::set<size_t> starts;
        if (bits == 64) {
            for (auto [st, en] : functions) {
                if (st >= low && st < high) starts.insert(st);
            }
        } else {
            for (const auto& s : sections) {
                if ((s.flags & kSecExec) == 0) continue;
                size_t from = std::max(low, s.rva);
                size_t to = std::min(high, s.rva + s.rawSize);
                if (from >= to) continue;
                auto code = at(from, to - from);
                if (!code) continue;
                for (size_t i = 0; i + 3 <= code->size(); ++i) {
                    if ((*code)[i] == 0x55 && (*code)[i + 1] == 0x8B && (*code)[i + 2] == 0xEC) {
                        starts.insert(from + i);
                    }
                }
                for (size_t i = 1; i < code->size(); ++i) {
                    if (((from + i) % 16) == 0 && (*code)[i - 1] == 0xCC && (*code)[i] != 0xCC) {
                        starts.insert(from + i);
                    }
                }
            }
        }
        std::set<size_t> durations;
        for (size_t st : starts) {
            if (auto* a = analysis(st, cache)) {
                if (a->states.contains(stateOff)) {
                    durations.insert(a->remaining.begin(), a->remaining.end());
                }
            }
        }
        if (durations.size() != 1) {
            if (err) *err = "Duration member ambiguous (" + std::to_string(durations.size()) + ")";
            return std::nullopt;
        }
        const size_t durationOff = *durations.begin();

        std::vector<Layout> layouts;
        for (std::string_view infoName : {kRttiInfo1, kRttiInfo2}) {
            auto tables = vtables(infoName);
            std::vector<const Vtable*> prims;
            for (const auto& t : tables)
                if (t.offset == 0) prims.push_back(&t);
            if (prims.size() != 1) continue;
            const auto* prim = prims[0];
            std::set<size_t> fields;
            for (size_t m : prim->methods) {
                if (auto* a = analysis(m, cache)) fields.insert(a->fields.begin(), a->fields.end());
            }
            if (fields.empty()) continue;
            std::vector<size_t> idFields(fields.begin(), fields.end());
            for (const auto& t : tables) {
                if (t.offset == 0) continue;
                for (size_t m : t.methods) {
                    auto* ma = analysis(m, cache);
                    if (!ma) continue;
                    auto calls = ma->calls;
                    for (size_t target : calls) {
                        if (!executable(target, 1)) continue;
                        auto* ta = analysis(target, cache);
                        if (!ta) continue;
                        std::vector<size_t> posList, bufList;
                        for (auto [orig, rva] : ta->stores) {
                            if (orig == Origin::Position)
                                posList.push_back(rva);
                            else if (orig == Origin::Buffered)
                                bufList.push_back(rva);
                        }
                        if (posList.size() == 1 && bufList.size() == 1 && posList[0] != bufList[0]) {
                            layouts.push_back(Layout{audio.rva, prim->rva, t.rva, t.offset, stateOff, idFields,
                                                     posList[0], bufList[0], durationOff});
                        }
                    }
                }
            }
        }
        std::sort(layouts.begin(), layouts.end(), [](const Layout& a, const Layout& b) {
            return std::tie(a.info, a.position, a.duration) < std::tie(b.info, b.position, b.duration);
        });
        layouts.erase(std::unique(layouts.begin(), layouts.end()), layouts.end());
        if (layouts.size() != 1) {
            if (err) *err = "Clock/interface candidates: " + std::to_string(layouts.size());
            return std::nullopt;
        }
        return layouts[0];
    }
};

// ---------- 只读进程内存采样器 ----------

struct ProcessHandle {
    UniqueHandle h;
    ProcessHandle() = default;
    explicit ProcessHandle(HANDLE handle) noexcept : h(handle) {}
    ~ProcessHandle() = default;
    ProcessHandle(const ProcessHandle&) = delete;
    ProcessHandle& operator=(const ProcessHandle&) = delete;
    ProcessHandle(ProcessHandle&&) noexcept = default;
    ProcessHandle& operator=(ProcessHandle&&) noexcept = default;

    bool alive() const {
        if (!h) return false;
        DWORD code = 0;
        return GetExitCodeProcess(h.get(), &code) && code == STILL_ACTIVE;
    }

    std::optional<std::vector<uint8_t>> read(uint64_t addr, size_t n) const {
        if (!h || n == 0 || n > 16u * 1024u * 1024u || !userPointer(addr, n) || !alive()) return std::nullopt;
        std::vector<uint8_t> data(n);
        SIZE_T actual = 0;
        if (!ReadProcessMemory(h.get(), reinterpret_cast<LPCVOID>(addr), data.data(), n, &actual) || actual != n) {
            return std::nullopt;
        }
        return data;
    }
};

struct ModuleInfo {
    uint64_t base = 0;
    size_t size = 0;
    std::filesystem::path path;
};

std::optional<ModuleInfo> findCloudMusicDll(const NeteaseTarget& target) {
    UniqueHandle snap(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, target.pid));
    if (!snap) return std::nullopt;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    std::vector<ModuleInfo> found;
    if (Module32FirstW(snap.get(), &me)) {
        do {
            if (_wcsicmp(me.szModule, L"cloudmusic.dll") == 0) {
                std::filesystem::path p(me.szExePath);
                if (p.parent_path() == target.executable.parent_path()) {
                    found.push_back(ModuleInfo{reinterpret_cast<uint64_t>(me.modBaseAddr),
                                               static_cast<size_t>(me.modBaseSize), std::move(p)});
                }
            }
        } while (Module32NextW(snap.get(), &me));
    }
    snap.reset();
    if (found.size() != 1) return std::nullopt;
    return found[0];
}

std::optional<std::string> parsePlayId(std::span<const uint8_t> data, size_t ptrSize, const ProcessHandle& proc) {
    auto wordAt = [&](size_t at, uint64_t& out) -> bool {
        if (ptrSize == 8) return readU64(data, at, out);
        uint32_t v = 0;
        if (!readU32(data, at, v)) return false;
        out = v;
        return true;
    };
    uint64_t len64 = 0, cap64 = 0;
    if (!wordAt(16, len64) || !wordAt(16 + ptrSize, cap64)) return std::nullopt;
    if (len64 == 0 || len64 > 96 || cap64 < len64 || cap64 > 4096) return std::nullopt;
    const size_t len = static_cast<size_t>(len64);
    std::vector<uint8_t> content;
    if (cap64 < 16) {
        if (len > 15 || data.size() < len) return std::nullopt;
        content.assign(data.begin(), data.begin() + len);
    } else {
        uint64_t p = 0;
        if (!wordAt(0, p) || !userPointer(p, len)) return std::nullopt;
        auto buf = proc.read(p, len);
        if (!buf) return std::nullopt;
        content = std::move(*buf);
    }
    std::string text(reinterpret_cast<const char*>(content.data()), content.size());
    for (unsigned char c : text) {
        if (!std::isalnum(c) && c != '_') return std::nullopt;
    }
    auto sep = text.find('_');
    std::string id = (sep == std::string::npos) ? text : text.substr(0, sep);
    if (id.empty() || id.size() > 32) return std::nullopt;
    for (unsigned char c : id) {
        if (!std::isdigit(c)) return std::nullopt;
    }
    return id;
}

struct Identity {
    uint64_t pointer = 0;
    std::string id;
    std::vector<uint8_t> field;
    std::vector<uint8_t> header;
    bool operator==(const Identity& o) const = default;
};

struct Reader {
    NeteaseTarget target;
    ProcessHandle process;
    uint64_t base = 0;
    Image image;
    Layout layout;
    std::optional<uint64_t> object;
    std::optional<std::pair<size_t, size_t>> link;
    std::optional<size_t> idField;
    std::string lastSongId;
    std::chrono::steady_clock::time_point lastSongSince{};

    static std::optional<Reader> connect(const NeteaseTarget& t, NeteaseNativeFailureKind* failKindOut,
                                         NeteaseDllSignature* sigOut, std::string* err) {
        auto setFail = [&](NeteaseNativeFailureKind kind, const char* msg) -> std::optional<Reader> {
            if (failKindOut) *failKindOut = kind;
            if (err && msg) *err = msg;
            return std::nullopt;
        };

        // Check OpenProcess BEFORE reading cloudmusic.dll from disk to avoid wasted 256 MiB I/O on UAC-denied targets.
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, t.pid);
        if (!h) {
            const DWORD gle = GetLastError();
            const auto kind = (gle == ERROR_ACCESS_DENIED) ? NeteaseNativeFailureKind::Permanent
                                                           : NeteaseNativeFailureKind::Transient;
            return setFail(kind, "OpenProcess read-only denied");
        }
        ProcessHandle proc(h);

        auto mod = findCloudMusicDll(t);
        if (!mod) {
            return setFail(NeteaseNativeFailureKind::Transient, "cloudmusic.dll module not found");
        }
        if (sigOut) {
            *sigOut = buildDllSignature(t.pid, mod->path);
        }

        std::ifstream f(mod->path, std::ios::binary | std::ios::ate);
        if (!f) {
            return setFail(NeteaseNativeFailureKind::Transient, "failed to open cloudmusic.dll");
        }
        auto fsize = f.tellg();
        if (fsize <= 0 || fsize > 256 * 1024 * 1024) {
            return setFail(NeteaseNativeFailureKind::Permanent, "cloudmusic.dll file size out of bounds");
        }
        std::vector<uint8_t> bytes(static_cast<size_t>(fsize));
        f.seekg(0);
        if (!f.read(reinterpret_cast<char*>(bytes.data()), fsize)) {
            return setFail(NeteaseNativeFailureKind::Transient, "failed to read cloudmusic.dll");
        }

        auto img = Image::parse(std::move(bytes));
        if (!img || img->size != mod->size) {
            return setFail(NeteaseNativeFailureKind::Permanent, "PE parse or size mismatch");
        }
        auto hdr = proc.read(mod->base, 4096);
        if (!hdr) {
            return setFail(NeteaseNativeFailureKind::Transient, "failed to read loaded DLL header");
        }
        uint32_t pe = 0, ts = 0, sz = 0;
        if (!readU32(*hdr, 0x3c, pe) || !readU32(*hdr, pe + 8, ts) || !readU32(*hdr, pe + 24 + 56, sz)) {
            return setFail(NeteaseNativeFailureKind::Permanent, "invalid loaded DLL PE header");
        }
        if (ts != img->timestamp || sz != img->size) {
            return setFail(NeteaseNativeFailureKind::Permanent, "loaded DLL header mismatch");
        }
        auto lay = img->discover(err);
        if (!lay) {
            if (failKindOut) *failKindOut = NeteaseNativeFailureKind::Permanent;
            return std::nullopt;
        }

        Reader r;
        r.target = t;
        r.process = std::move(proc);
        r.base = mod->base;
        r.image = std::move(*img);
        r.layout = std::move(*lay);
        return r;
    }

    std::optional<uint64_t> locate() const {
        const size_t p = image.ptr();
        const uint64_t needle = base + layout.audio;
        std::vector<uint64_t> found;
        for (const auto& s : image.sections) {
            if ((s.flags & kSecWrite) == 0 || (s.flags & kSecExec) != 0 || s.virtualSize > 16u * 1024u * 1024u)
                continue;
            auto data = process.read(base + s.rva, s.virtualSize);
            if (!data) continue;
            for (size_t off = 0; off + p <= data->size(); off += p) {
                uint64_t w = 0;
                if (image.word(*data, off, w) && w == needle) {
                    found.push_back(base + s.rva + off);
                }
            }
        }
        if (found.size() != 1) return std::nullopt;
        return found[0];
    }

    std::optional<std::vector<uint8_t>> infoHeader(uint64_t p) const {
        const size_t ptrSize = image.ptr();
        auto data = process.read(p, layout.secondaryOffset + ptrSize);
        if (!data) return std::nullopt;
        uint64_t w0 = 0, w1 = 0;
        if (!image.word(*data, 0, w0) || !image.word(*data, layout.secondaryOffset, w1)) return std::nullopt;
        if (w0 != base + layout.info || w1 != base + layout.secondary) return std::nullopt;
        return data;
    }

    std::optional<Identity> readIdentity(std::span<const uint8_t> objBytes) {
        uint64_t vtbl = 0;
        if (!image.word(objBytes, 0, vtbl) || vtbl != base + layout.audio) return std::nullopt;
        const size_t ptrSize = image.ptr();
        if (!link) {
            struct Cand {
                uint64_t p;
                size_t at;
                size_t adj;
            };
            std::vector<Cand> cands;
            const size_t limit = std::min<size_t>(objBytes.size(), 512);
            for (size_t off = ptrSize; off + ptrSize <= limit; off += ptrSize) {
                uint64_t val = 0;
                if (!image.word(objBytes, off, val)) continue;
                for (size_t adj : {size_t(0), layout.secondaryOffset}) {
                    if (val < adj) continue;
                    uint64_t p = val - adj;
                    if (!userPointer(p, ptrSize)) continue;
                    if (infoHeader(p)) cands.push_back({p, off, adj});
                }
            }
            std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.p < b.p; });
            cands.erase(
                std::unique(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.p == b.p; }),
                cands.end());
            if (cands.size() != 1) return std::nullopt;
            link = std::make_pair(cands[0].at, cands[0].adj);
        }
        uint64_t rawPtr = 0;
        if (!image.word(objBytes, link->first, rawPtr) || rawPtr < link->second) return std::nullopt;
        const uint64_t infoPtr = rawPtr - link->second;
        auto hdr = infoHeader(infoPtr);
        if (!hdr) return std::nullopt;
        const size_t strSize = 16 + 2 * ptrSize;
        if (!idField) {
            if (layout.idFields.empty()) return std::nullopt;
            const size_t first = layout.idFields.front();
            bool okFirst = false;
            for (size_t off : layout.idFields) {
                auto buf = process.read(infoPtr + off, strSize);
                if (buf && parsePlayId(*buf, ptrSize, process)) {
                    if (off == first) okFirst = true;
                }
            }
            if (!okFirst) return std::nullopt;
            idField = first;
        }
        auto field = process.read(infoPtr + *idField, strSize);
        if (!field) return std::nullopt;
        auto id = parsePlayId(*field, ptrSize, process);
        if (!id) return std::nullopt;
        return Identity{infoPtr, *id, std::move(*field), std::move(*hdr)};
    }

    std::optional<NeteaseNativeSample> sample(std::string* err) {
        if (!process.alive()) {
            if (err) *err = "process exited";
            return std::nullopt;
        }
        if (!object) {
            object = locate();
            if (!object) {
                if (err) *err = "AudioPlayer instance not found";
                return std::nullopt;
            }
        }
        const size_t sz = std::max<size_t>({layout.state + 4, layout.duration + 8, 512});
        auto before = process.read(*object, sz);
        if (!before) return std::nullopt;
        auto id1 = readIdentity(*before);
        if (!id1) return std::nullopt;
        double dur1 = 0.0, pos = 0.0, dur2 = 0.0;
        if (!readF64(*before, layout.duration, dur1)) return std::nullopt;
        auto posBytes = process.read(base + layout.position, 8);
        if (!posBytes || !readF64(*posBytes, 0, pos)) return std::nullopt;
        auto after = process.read(*object, sz);
        if (!after) return std::nullopt;
        auto id2 = readIdentity(*after);
        if (!id2 || !readF64(*after, layout.duration, dur2)) return std::nullopt;
        uint32_t st1 = 0, st2 = 0;
        if (!readU32(*before, layout.state, st1) || !readU32(*after, layout.state, st2)) return std::nullopt;
        if (*id1 != *id2 || std::bit_cast<uint64_t>(dur1) != std::bit_cast<uint64_t>(dur2) || st1 != st2) {
            if (err) *err = "inconsistent double read";
            return std::nullopt;
        }
        if (!std::isfinite(pos) || !std::isfinite(dur2) || dur2 <= 0.0 || dur2 > 86400.0 || pos < 0.0 || pos > dur2) {
            if (err) *err = "invalid position or duration";
            return std::nullopt;
        }
        if (st2 != 1 && st2 != 2) {
            if (err) *err = "playback state not active";
            return std::nullopt;
        }
        const auto now = std::chrono::steady_clock::now();
        if (lastSongId != id2->id) {
            lastSongId = id2->id;
            lastSongSince = now;
            if (err) *err = "song switching settle";
            return std::nullopt;
        }
        if (now - lastSongSince < std::chrono::milliseconds(160)) {
            if (err) *err = "song settling";
            return std::nullopt;
        }
        NeteaseNativeSample s;
        s.songId.assign(id2->id.begin(), id2->id.end());
        s.position = pos;
        s.duration = dur2;
        s.playing = (st2 == 1);
        s.controlReady = true;
        s.capturedMs = GetTickCount64();
        return s;
    }
};

std::mutex g_readerMutex;
std::optional<Reader> g_reader;
NeteaseNativeNegativeCache g_negativeCache;

} // namespace

bool NeteaseNative::hasPlayerWindow() {
    return FindWindowExW(nullptr, nullptr, L"OrpheusBrowserHost", nullptr) != nullptr;
}

ULONGLONG NeteaseNative::failureCooldownUntilMs(DWORD pid) {
    if (pid == 0) return 0;
    std::lock_guard lock(g_readerMutex);
    return static_cast<ULONGLONG>(g_negativeCache.cooldownUntilMs(static_cast<uint32_t>(pid), GetTickCount64()));
}

std::vector<NeteaseTarget> NeteaseNative::findPlayers() {
    std::vector<NeteaseTarget> out;
    std::set<DWORD> seenPids;
    HWND prev = nullptr;
    while (HWND hwnd = FindWindowExW(nullptr, prev, L"OrpheusBrowserHost", nullptr)) {
        prev = hwnd;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || !seenPids.insert(pid).second) continue;
        auto exePath = queryProcessPath(pid);
        if (exePath.empty()) continue;
        std::filesystem::path exe(exePath);
        if (_wcsicmp(exe.filename().c_str(), L"cloudmusic.exe") != 0) continue;
        std::error_code ec;
        bool bgOk = std::filesystem::is_regular_file(exe.parent_path() / L"package" / L"orpheus.ntpk", ec);
        out.push_back(NeteaseTarget{pid, std::move(exe), bgOk});
    }
    return out;
}

std::optional<NeteaseNativeSample> NeteaseNative::read(const NeteaseTarget& target, std::string* errorOut) {
    std::lock_guard lock(g_readerMutex);
    if (!g_reader || g_reader->target != target || !g_reader->process.alive()) {
        const ULONGLONG nowMs = GetTickCount64();
        const std::filesystem::path expectedDll = target.executable.parent_path() / L"cloudmusic.dll";
        NeteaseDllSignature sig = buildDllSignature(target.pid, expectedDll);
        if (g_negativeCache.shouldSuppress(sig, nowMs, errorOut)) {
            return std::nullopt;
        }
        NeteaseNativeFailureKind failKind = NeteaseNativeFailureKind::Transient;
        std::string connectErr;
        g_reader = Reader::connect(target, &failKind, &sig, &connectErr);
        if (!g_reader) {
            g_negativeCache.recordFailure(sig, failKind, nowMs, connectErr);
            if (errorOut) *errorOut = std::move(connectErr);
            return std::nullopt;
        }
        g_negativeCache.recordSuccess(static_cast<uint32_t>(target.pid));
    }
    auto res = g_reader->sample(errorOut);
    if (!res) g_reader->object.reset();
    return res;
}

bool NeteaseNative::inspectImage(const std::filesystem::path& dllPath, std::string* summaryOut) {
    std::ifstream f(dllPath, std::ios::binary | std::ios::ate);
    if (!f) {
        if (summaryOut) *summaryOut = "open failed";
        return false;
    }
    auto fsize = f.tellg();
    if (fsize <= 0 || fsize > 256 * 1024 * 1024) return false;
    std::vector<uint8_t> bytes(static_cast<size_t>(fsize));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(bytes.data()), fsize)) return false;
    auto img = Image::parse(std::move(bytes));
    if (!img) {
        if (summaryOut) *summaryOut = "PE parse failed";
        return false;
    }
    std::string err;
    auto lay = img->discover(&err);
    if (!lay) {
        if (summaryOut) *summaryOut = err;
        return false;
    }
    if (summaryOut) {
        *summaryOut = "bits=" + std::to_string(img->bits) + " audio=" + std::to_string(lay->audio) +
                      " info=" + std::to_string(lay->info) + " state=" + std::to_string(lay->state) +
                      " duration=" + std::to_string(lay->duration) + " position=" + std::to_string(lay->position) +
                      " idFields=" + std::to_string(lay->idFields.size());
    }
    return true;
}

} // namespace island
