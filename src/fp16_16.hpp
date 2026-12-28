#pragma once

#include <cstdint>

#define TO_16_16(X)   (static_cast<int32_t>(static_cast<uint32_t>(X) << 16))
#define FROM_16_16(X) (static_cast<int32_t>(X) / (1 << 16))

#define ONE_16_16 TO_16_16(1)
