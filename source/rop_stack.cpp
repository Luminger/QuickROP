#include "rop_stack.hpp"

#include <algorithm>
#include <limits>

namespace quickrop::rop {

Stack::Stack(uint64_t image_base, size_t capacity)
    : max_bytes_(capacity), image_base_(image_base) {
    if (image_base < 0x1000 || image_base >= (1ULL << 48) || image_base % 4096 != 0 ||
        capacity < 4096 || capacity > kMaxChainBytes) {
        error_ = "invalid image base or ROP capacity";
    }
}

bool Stack::ensure(size_t end) {
    if (end > max_bytes_) return false;
    if (end > bytes_.size()) {
        const size_t grown = std::min(max_bytes_, std::max(end, std::max(size_t{4096},
                                                                bytes_.size() * 2)));
        bytes_.resize(grown);
    }
    return true;
}

bool Stack::frame(size_t length) {
    if (!valid()) return false;
    if (cursor_ > max_bytes_ || length > max_bytes_ - cursor_ ||
        !ensure(cursor_ + length)) {
        error_ = "ROP stack capacity exceeded";
        return false;
    }
    cursor_ += length;
    return true;
}

bool Stack::q(size_t offset, uint64_t value) {
    if (!valid()) return false;
    if (offset > max_bytes_ || max_bytes_ - offset < 8 || !ensure(offset + 8)) {
        error_ = "ROP qword outside capacity";
        return false;
    }
    for (size_t i = 0; i < 8; ++i) {
        bytes_[offset + i] = static_cast<uint8_t>(value >> (i * 8));
    }
    return true;
}

bool Stack::q_here(size_t offset, uint64_t value) {
    if (!valid()) return false;
    if (offset > std::numeric_limits<size_t>::max() - cursor_) {
        error_ = "ROP offset overflow";
        return false;
    }
    return q(cursor_ + offset, value);
}

bool Stack::x8(uint64_t target, uint64_t next, uint64_t x20, uint64_t x21, uint64_t x19) {
    return q_here(0, target) && q_here(0x10, x21) && q_here(0x18, x20) &&
           q_here(0x20, x19) && q_here(0x28, next) && frame(0x30);
}

bool Stack::data(std::span<const uint8_t> data, uint64_t next,
                 const std::array<uint64_t, 9>& registers) {
    if (!valid()) return false;
    if (data.size() > DATA_ISLAND_SAFE) {
        error_ = "unsafe DATA_GADGET island size";
        return false;
    }
    if (cursor_ > max_bytes_ || max_bytes_ - cursor_ < 0x4c0 ||
        !ensure(cursor_ + 0x4c0)) {
        error_ = "ROP data outside capacity";
        return false;
    }
    std::copy(data.begin(), data.end(), bytes_.begin() + cursor_ + 0x50);
    const size_t offsets[] = {0x470, 0x478, 0x480, 0x488, 0x490,
                              0x498, 0x4a0, 0x4a8, 0x4b0};
    for (size_t i = 0; i < registers.size(); ++i) {
        if (!q_here(offsets[i], registers[i])) return false;
    }
    return q_here(0x4b8, next) && frame(0x4c0);
}

bool Stack::pure_blr(uint64_t next, uint64_t x20, uint64_t x19) {
    return q_here(0x20, x20) && q_here(0x28, x19) && q_here(0x38, next) && frame(0x40);
}

bool Stack::mov_w0_2(uint64_t next, uint64_t x19) {
    return q_here(0x10, x19) && q_here(0x18, next) && frame(0x20);
}

bool Stack::mov_x2_x0(uint64_t next) {
    return q_here(0x18, next) && frame(0x20);
}

bool Stack::mov_x1_x0(uint64_t next, uint64_t x20, uint64_t x19) {
    return q_here(0, x20) && q_here(8, x19) && q_here(0x18, next) && frame(0x20);
}

bool Stack::mov_x1_x20(uint64_t next, const std::array<uint64_t, 7>& registers) {
    const size_t offsets[] = {0x50, 0x58, 0x60, 0x68, 0x70, 0x78, 0x80};
    for (size_t i = 0; i < registers.size(); ++i) {
        if (!q_here(offsets[i], registers[i])) return false;
    }
    return q_here(0x88, next) && frame(0x90);
}

bool Stack::zero_x0(uint64_t next) {
    return q_here(0x18, next) && frame(0x20);
}

bool Stack::load_handle(uint64_t next, uint64_t base) {
    return q_here(0, base) && q_here(8, next) && frame(0x10);
}

bool Stack::call_x3x4(uint64_t next, uint64_t x19, uint64_t x20) {
    return q_here(0x90, x20) && q_here(0x98, x19) && q_here(0xa8, next) && frame(0xb0);
}

bool Stack::writer(uint64_t next, uint64_t x20, uint64_t x19, uint64_t x21, uint64_t x29) {
    return q_here(0, x21) && q_here(0x10, x20) && q_here(0x18, x19) &&
           q_here(0x20, x29) && q_here(0x28, next) && frame(0x30);
}

bool Stack::return_frame(uint64_t fp) {
    return q_here(0, 0) && q_here(0x10, 0) && q_here(0x18, 0) && q_here(0x20, fp) &&
           q_here(0x28, api(rva::EPILOGUE)) && frame(0x30);
}

}
