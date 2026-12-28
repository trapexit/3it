#pragma once

#include <cstdint>

#define TO_12_20(X)   (static_cast<int32_t>(static_cast<uint32_t>(X) << 20))
#define FROM_12_20(X) (static_cast<int32_t>(X) / (1 << 20))

#define ONE_12_20 TO_12_20(1)
