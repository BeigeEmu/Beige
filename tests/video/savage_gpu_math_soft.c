/* The lane's arithmetic in software binary64 (as the kernel runs it), for
   savage_gpu_math_test.c. */
#define SAVAGE_GPU_SOFT64
#include "../../src/video/vid_s3_savage_gpu_math.h"

float
savage_test_log2_soft(float x)
{
    return sg_log2_base(x);
}
