#ifndef ADPCM_H_
#define ADPCM_H_

#include "main.h"

/* 将 4-bit IMA-ADPCM 数据流解码为 8-bit 有符号 PCM，返回实际写入的采样数。 */
u32 AdpcmDecodeToS8(const u8 *input, u32 input_bytes, s8 *output, u32 max_samples);

#endif
