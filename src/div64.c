/* 64-bit division. The compiler's own (libgcc) is three copies of a fast one,
 * 3 KB; this is one slow one, and here it's a few divisions per picture. It's
 * linked instead of libgcc's because it has the same names. */
#include <stdint.h>

static uint64_t divide(uint64_t n, uint64_t d, uint64_t *rest)
{
	uint32_t hi = n >> 32, lo = n, d32 = d;
	uint64_t r = 0;
	int bits = 64;

	if (!(d >> 32) && d32) {	/* the upper half in one go */
		uint32_t q = hi / d32;
		r = hi % d32;
		n = (uint64_t)lo << 32 | q;
		if (!r) {		/* and the lower one too */
			*rest = lo % d32;
			return (uint64_t)q << 32 | lo / d32;
		}
		bits = 32;
		/* n: what's left to divide, on its way out at the top, and the
		 * answer, coming in at the bottom */
	}
	while (bits--) {
		r = r << 1 | n >> 63;
		n <<= 1;
		if (r >= d) {
			r -= d;
			n |= 1;
		}
	}
	*rest = r;
	return n;
}

uint64_t __udivdi3(uint64_t n, uint64_t d)
{
	uint64_t r;
	return divide(n, d, &r);
}

uint64_t __umoddi3(uint64_t n, uint64_t d)
{
	uint64_t r;
	divide(n, d, &r);
	return r;
}

int64_t __divdi3(int64_t n, int64_t d)
{
	uint64_t r, q = divide(n < 0 ? -(uint64_t)n : n, d < 0 ? -(uint64_t)d : d, &r);
	return (n < 0) != (d < 0) ? -q : q;
}
