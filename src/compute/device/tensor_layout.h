/* The producer C interface fixes these element codes and the tensor rank limit.
 * Device storage checks the layout before it accepts a tensor. */
#pragma once

/* The element types of an imported tensor (DLPack's, as caliper._native maps them). */
typedef enum caliper_producer_dtype {
    CALIPER_PRODUCER_F32 = 0,
    CALIPER_PRODUCER_F16 = 1,
    CALIPER_PRODUCER_BF16 = 2,
    CALIPER_PRODUCER_I32 = 3,
    CALIPER_PRODUCER_U32 = 4,
    CALIPER_PRODUCER_I64 = 5,
    CALIPER_PRODUCER_U8 = 6,
    CALIPER_PRODUCER_U16 = 7
} caliper_producer_dtype;

/* The shape array in caliper_producer_tensor fixes the rank limit. */
#define CALIPER_PRODUCER_MAX_DIMS 8u
