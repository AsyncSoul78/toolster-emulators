// Общее для прослоек SNES и NES: пересчёт звука, блоб для страницы, отпечаток сохранения.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <vector>
#include <emscripten.h>
#define API extern "C" EMSCRIPTEN_KEEPALIVE

static const int CORE_RATE = 48000, OUT_CAP = 16384;
static int16_t outAudio[OUT_CAP * 2];
static std::vector<uint8_t> blobData;

API void* emu_blob(void) { return blobData.data(); }
API int emu_blob_size(void) { return (int) blobData.size(); }
API void emu_blob_free(void) { std::vector<uint8_t>().swap(blobData); }
API int16_t* emu_audio(void) { return outAudio; }

// Кубический пересчёт частоты; при ускорении игры - среднее по отрезку, иначе высокие частоты превратились бы в свист.
struct Resampler {
	float h[4][2]; double pos; double acc[2]; double left;
	void clear() { std::memset(this, 0, sizeof(*this)); }
	int run(const float* in, int n, double step) {
		int out = 0;
		if (step > 1.5) {
			for (int i = 0; i < n; ++i) {
				acc[0] += in[i * 2]; acc[1] += in[i * 2 + 1]; left += 1;
				if (left >= step && out < OUT_CAP) { put(out++, acc[0] / left, acc[1] / left); acc[0] = acc[1] = 0; left -= step; if (left < 0.01) { left = 0; } else { left = 0; } }
			}
			return out;
		}
		for (int i = 0; i < n; ++i) {
			std::memmove(h[0], h[1], sizeof(float) * 6);
			h[3][0] = in[i * 2]; h[3][1] = in[i * 2 + 1];
			while (pos < 1 && out < OUT_CAP) {
				double v[2];
				for (int c = 0; c < 2; ++c) {
					double a = h[0][c], b = h[1][c], d = h[2][c], e = h[3][c], t = pos;
					v[c] = b + 0.5 * t * (d - a + t * (2 * a - 5 * b + 4 * d - e + t * (3 * (b - d) + e - a)));
				}
				put(out++, v[0], v[1]);
				pos += step;
			}
			pos -= 1;
		}
		return out;
	}
	static void put(int i, double l, double r) { outAudio[i * 2] = s16(l); outAudio[i * 2 + 1] = s16(r); }
	static int16_t s16(double v) { v *= 32767; return (int16_t) (v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
};

static uint32_t fingerprint(const uint8_t* p, size_t n) {
	uint32_t h = 2166136261u ^ (uint32_t) n;
	size_t i = 0;
	for (; i + 4 <= n; i += 4) { uint32_t w; std::memcpy(&w, p + i, 4); h = (h ^ w) * 16777619u; h ^= h >> 15; }
	for (; i < n; ++i) { h = (h ^ p[i]) * 16777619u; }
	return h;
}
