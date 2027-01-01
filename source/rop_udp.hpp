#pragma once

#include "rop_stack.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace quickrop::rop {

struct SocketAddress {
    std::array<uint8_t, 4> ip{};
    uint16_t port = 0;
};

std::array<uint8_t, 16> sockaddr(SocketAddress address);
bool mov_w0_2_x19(Stack& stack, uint64_t x19, uint64_t next_rva);
bool connect(Stack& stack, SocketAddress remote, uint64_t fd_scratch);
bool header_word(Stack& stack, uint64_t packet, size_t index, uint64_t word, uint64_t next);
bool send_scratch(Stack& stack, uint64_t fd_scratch, uint64_t packet, uint64_t length,
                  uint64_t next, uint64_t restore_x19, uint64_t restore_x20);

}
