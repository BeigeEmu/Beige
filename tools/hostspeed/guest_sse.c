/* Beige: the host speed test's transforms in SSE (guest.c). */
#include <xmmintrin.h>

void
transform_sse(const float *m, float light, const float *in, float *o, int n)
{
    const __m128 c0 = _mm_load_ps(m);
    const __m128 c1 = _mm_load_ps(m + 4);
    const __m128 c2 = _mm_load_ps(m + 8);
    const __m128 c3 = _mm_load_ps(m + 12);
    const __m128 ll = _mm_set_ss(light);

    for (int i = 0; i < n; i++, in += 4, o += 4) {
        __m128 v = _mm_load_ps(in);
        __m128 r = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(v, v, 0x00), c0),
                                         _mm_mul_ps(_mm_shuffle_ps(v, v, 0x55), c1)),
                              _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(v, v, 0xaa), c2), c3));
        __m128 w = _mm_shuffle_ps(r, r, 0xff);
        __m128 e = _mm_rcp_ps(w);
        __m128 d = _mm_mul_ps(v, c0);

        e = _mm_sub_ps(_mm_add_ps(e, e), _mm_mul_ps(w, _mm_mul_ps(e, e)));
        d = _mm_add_ss(_mm_add_ss(d, _mm_shuffle_ps(d, d, 0x55)), _mm_movehl_ps(d, d));
        d = _mm_max_ss(_mm_mul_ss(d, ll), _mm_setzero_ps());
        _mm_store_ps(o, _mm_mul_ps(r, e));
        _mm_store_ss(o + 3, d);
    }
}
