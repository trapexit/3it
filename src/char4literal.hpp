#pragma once

#include <cstdint>

#define CHAR4LITERAL(A,B,C,D) \
  ((static_cast<uint32_t>(static_cast<uint8_t>(A)) << 24) | \
   (static_cast<uint32_t>(static_cast<uint8_t>(B)) << 16) | \
   (static_cast<uint32_t>(static_cast<uint8_t>(C)) <<  8) | \
   (static_cast<uint32_t>(static_cast<uint8_t>(D)) <<  0))
