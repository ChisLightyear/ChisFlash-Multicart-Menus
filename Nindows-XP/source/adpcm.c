#include "adpcm.h"

static const s8 sIndexTable[16] = {
	-1, -1, -1, -1, 2, 4, 6, 8,
	-1, -1, -1, -1, 2, 4, 6, 8
};

static const u16 sStepTable[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
	19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
	50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
	130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
	337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
	876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
	2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
	5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
	15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static inline s16 DecodeNibble(u8 nibble, s32 *predictor, s32 *step_index) {
	s32 step = sStepTable[*step_index];
	s32 diff = step >> 3;
	if (nibble & 1) diff += step >> 2;
	if (nibble & 2) diff += step >> 1;
	if (nibble & 4) diff += step;
	if (nibble & 8) *predictor -= diff;
	else *predictor += diff;

	if (*predictor > 32767) *predictor = 32767;
	else if (*predictor < -32768) *predictor = -32768;

	*step_index += sIndexTable[nibble & 0x0F];
	if (*step_index < 0) *step_index = 0;
	else if (*step_index > 88) *step_index = 88;
	return (s16)*predictor;
}

u32 AdpcmDecodeToS8(const u8 *input, u32 input_bytes, s8 *output, u32 max_samples) {
	s32 predictor = 0;
	s32 step_index = 0;
	u32 out_count = 0;

	for (u32 i = 0; i < input_bytes && out_count < max_samples; i++) {
		u8 packed = input[i];
		s16 lo = DecodeNibble(packed & 0x0F, &predictor, &step_index);
		output[out_count++] = (s8)(lo >> 8);
		if (out_count >= max_samples) break;
		s16 hi = DecodeNibble((packed >> 4) & 0x0F, &predictor, &step_index);
		output[out_count++] = (s8)(hi >> 8);
	}
	return out_count;
}
