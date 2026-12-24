// softsf.c - the arithmetic the compiler calls by name when there is no hardware for it: 64 bit
// multiply, divide and shifts, and IEEE single precision (add, subtract, multiply, divide, compare,
// to and from whole numbers; round to nearest even, denormals, infinities and NaNs as IEEE has them).
// Written with 32 bit operations only, so nothing here calls itself.
// Inside cnode nothing uses floating point hardware (the image is built with -mgeneral-regs-only), so
// the vCPC's single precision service and its 64 bit divisions come here. The same file is the
// vCPC's src/amiga/softsf.c, written for a 68020 with no FPU (its tools/amiga/sftest.c runs it on
// a PC against the PC's own arithmetic).   <--- CHANGED (this header only)
// © 2026 Cyborg Unicorn Pty Ltd - MIT License
#ifdef SF_TEST
#define N(x) sf_##x
typedef unsigned int u32;
typedef int s32;
#else
#define N(x) __##x
typedef unsigned long u32;
typedef long s32;
#endif
typedef unsigned long long u64;
typedef long long s64;

// ---------------------------------------------------------------- 64 bit
typedef struct { u32 hi, lo; } W2;
static W2 split(u64 v) { W2 w; w.hi = (u32)(v >> 32); w.lo = (u32)v; return w; }
static u64 join(u32 hi, u32 lo) { return ((u64)hi << 32) | lo; }
// 32 x 32 -> 64, in 16 bit pieces
static W2 mul32(u32 a, u32 b)
{
	u32 al = a & 0xFFFF, ah = a >> 16, bl = b & 0xFFFF, bh = b >> 16;
	u32 ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh, mid, c = 0; W2 r;
	mid = lh + hl; if (mid < lh) { c = 0x10000UL; }
	r.lo = ll + ((mid & 0xFFFF) << 16);
	r.hi = hh + (mid >> 16) + c + (r.lo < ll ? 1 : 0);
	return r;
}
u64 N(muldi3)(u64 a, u64 b)
{
	W2 x = split(a), y = split(b), r = mul32(x.lo, y.lo);
	r.hi += x.lo * y.hi + x.hi * y.lo;
	return join(r.hi, r.lo);
}
u64 N(udivmoddi4)(u64 a, u64 b, u64 *rem)
{
	W2 n = split(a), d = split(b); u32 qh = 0, ql = 0, rh = 0, rl = 0; int i;
	if (d.hi == 0 && d.lo == 0) { if (rem) { *rem = 0; } return 0; }
	if (n.hi == 0 && d.hi == 0) { if (rem) { *rem = join(0, n.lo % d.lo); } return join(0, n.lo / d.lo); }
	for (i = 0; i < 64; i++)
	{
		rh = (rh << 1) | (rl >> 31); rl = (rl << 1) | (n.hi >> 31);
		n.hi = (n.hi << 1) | (n.lo >> 31); n.lo <<= 1;
		qh = (qh << 1) | (ql >> 31); ql <<= 1;
		if (rh > d.hi || (rh == d.hi && rl >= d.lo))
		{
			u32 t = rl - d.lo;
			rh = rh - d.hi - (rl < d.lo ? 1 : 0); rl = t;
			ql |= 1;
		}
	}
	if (rem) { *rem = join(rh, rl); }
	return join(qh, ql);
}
u64 N(udivdi3)(u64 a, u64 b) { return N(udivmoddi4)(a, b, 0); }
u64 N(umoddi3)(u64 a, u64 b) { u64 r; N(udivmoddi4)(a, b, &r); return r; }
static u64 neg64(u64 v) { W2 w = split(v); w.lo = ~w.lo + 1; w.hi = ~w.hi + (w.lo == 0 ? 1 : 0); return join(w.hi, w.lo); }
s64 N(divdi3)(s64 a, s64 b)
{
	int na = (split((u64)a).hi >> 31) != 0, nb = (split((u64)b).hi >> 31) != 0;
	u64 q = N(udivmoddi4)(na ? neg64((u64)a) : (u64)a, nb ? neg64((u64)b) : (u64)b, 0);
	return (s64)(na != nb ? neg64(q) : q);
}
s64 N(moddi3)(s64 a, s64 b)
{
	int na = (split((u64)a).hi >> 31) != 0, nb = (split((u64)b).hi >> 31) != 0; u64 r;
	N(udivmoddi4)(na ? neg64((u64)a) : (u64)a, nb ? neg64((u64)b) : (u64)b, &r);
	return (s64)(na ? neg64(r) : r);
}
// the shifts are built from the two halves (a union: no 64 bit shift is used to make one)
#ifdef SF_TEST
typedef union { u64 v; struct { u32 lo, hi; } w; } U2;             // (the PC keeps the low half first)
#else
typedef union { u64 v; struct { u32 hi, lo; } w; } U2;
#endif
u64 N(ashldi3)(u64 a, int s)
{
	U2 u; u.v = a; s &= 63;
	if (s == 0) { return a; }
	if (s >= 32) { u.w.hi = u.w.lo << (s - 32); u.w.lo = 0; }
	else { u.w.hi = (u.w.hi << s) | (u.w.lo >> (32 - s)); u.w.lo <<= s; }
	return u.v;
}
u64 N(lshrdi3)(u64 a, int s)
{
	U2 u; u.v = a; s &= 63;
	if (s == 0) { return a; }
	if (s >= 32) { u.w.lo = u.w.hi >> (s - 32); u.w.hi = 0; }
	else { u.w.lo = (u.w.lo >> s) | (u.w.hi << (32 - s)); u.w.hi >>= s; }
	return u.v;
}
s64 N(ashrdi3)(s64 a, int s)
{
	U2 u; u32 sign; u.v = (u64)a; s &= 63; sign = (u.w.hi & 0x80000000UL) ? 0xFFFFFFFFUL : 0;
	if (s == 0) { return a; }
	if (s >= 32) { u.w.lo = (s == 32) ? u.w.hi : ((u.w.hi >> (s - 32)) | (sign << (64 - s))); u.w.hi = sign; }
	else { u.w.lo = (u.w.lo >> s) | (u.w.hi << (32 - s)); u.w.hi = (u.w.hi >> s) | (sign << (32 - s)); }
	return (s64)u.v;
}

// ---------------------------------------------------------------- IEEE single
typedef union { float f; u32 u; } FU;
#define QNAN 0x7FC00000UL
#define INF 0x7F800000UL
static int is_nan(u32 a) { return (a & 0x7FFFFFFFUL) > INF; }
// sign, exponent (biased) and a mantissa with its leading 1 at bit 26 (3 bits below the 24: guard,
// round, sticky): rounded to nearest even and packed
static u32 pack(u32 sign, int exp, u32 m)
{
	u32 grs; int n = 0;
	if (m == 0) { return sign; }
	while (m >= (1UL << 27)) { m = (m >> 1) | (m & 1); exp++; }
	while (m < (1UL << 26) && exp > 1) { m <<= 1; exp--; }
	while (exp < 1 && n < 40) { m = (m >> 1) | (m & 1); exp++; n++; }
	if (m < (1UL << 26)) { exp = 0; }                               // a denormal
	grs = m & 7; m >>= 3;
	if (grs > 4 || (grs == 4 && (m & 1)))
	{
		m++;
		if (m == (1UL << 24)) { m >>= 1; exp++; }
		else if (exp == 0 && m == (1UL << 23)) { exp = 1; }
	}
	if (exp >= 255) { return sign | INF; }
	return sign | ((u32)exp << 23) | (m & 0x7FFFFFUL);
}
// a finite number that is not 0: its exponent and its mantissa with the leading 1 at bit 23
static void unpack(u32 a, int *e, u32 *m)
{
	*e = (int)((a >> 23) & 255); *m = a & 0x7FFFFFUL;
	if (*e == 0) { *e = 1; while (!(*m & 0x800000UL)) { *m <<= 1; (*e)--; } }
	else { *m |= 0x800000UL; }
}
static u32 shr_sticky(u32 m, int n) { if (n <= 0) { return m; } if (n > 31) { return m ? 1 : 0; } return (m >> n) | ((m & ((1UL << n) - 1)) ? 1 : 0); }
static u32 add_u(u32 a, u32 b)
{
	u32 sa = a & 0x80000000UL, sb = b & 0x80000000UL, ma, mb, t; int ea, eb;
	if (is_nan(a) || is_nan(b)) { return QNAN; }
	if ((a & 0x7FFFFFFFUL) == INF) { return ((b & 0x7FFFFFFFUL) == INF && sa != sb) ? QNAN : a; }
	if ((b & 0x7FFFFFFFUL) == INF) { return b; }
	if ((a & 0x7FFFFFFFUL) == 0) { return (b & 0x7FFFFFFFUL) == 0 ? (sa & sb) : b; }
	if ((b & 0x7FFFFFFFUL) == 0) { return a; }
	unpack(a, &ea, &ma); unpack(b, &eb, &mb);
	ma <<= 3; mb <<= 3;
	if (ea < eb || (ea == eb && ma < mb)) { t = ma; ma = mb; mb = t; t = sa; sa = sb; sb = t; ea ^= eb; eb ^= ea; ea ^= eb; }
	mb = shr_sticky(mb, ea - eb);
	if (sa == sb) { return pack(sa, ea, ma + mb); }
	if (ma == mb) { return 0; }
	return pack(sa, ea, ma - mb);
}
float N(addsf3)(float a, float b) { FU x, y, r; x.f = a; y.f = b; r.u = add_u(x.u, y.u); return r.f; }
float N(subsf3)(float a, float b) { FU x, y, r; x.f = a; y.f = b; r.u = add_u(x.u, y.u ^ 0x80000000UL); return r.f; }
float N(mulsf3)(float a, float b)
{
	FU x, y, r; u32 sign, ma, mb, m; int ea, eb; W2 p;
	x.f = a; y.f = b; sign = (x.u ^ y.u) & 0x80000000UL;
	if (is_nan(x.u) || is_nan(y.u)) { r.u = QNAN; return r.f; }
	if ((x.u & 0x7FFFFFFFUL) == INF || (y.u & 0x7FFFFFFFUL) == INF)
	{
		r.u = ((x.u & 0x7FFFFFFFUL) == 0 || (y.u & 0x7FFFFFFFUL) == 0) ? QNAN : (sign | INF);
		return r.f;
	}
	if ((x.u & 0x7FFFFFFFUL) == 0 || (y.u & 0x7FFFFFFFUL) == 0) { r.u = sign; return r.f; }
	unpack(x.u, &ea, &ma); unpack(y.u, &eb, &mb);
	p = mul32(ma, mb);                                              // 2^46 to below 2^48
	m = (p.hi << 12) | (p.lo >> 20);
	if (p.lo & 0xFFFFFUL) { m |= 1; }
	r.u = pack(sign, ea + eb - 127, m);
	return r.f;
}
float N(divsf3)(float a, float b)
{
	FU x, y, r; u32 sign, ma, mb, q = 0; int ea, eb, e, i;
	x.f = a; y.f = b; sign = (x.u ^ y.u) & 0x80000000UL;
	if (is_nan(x.u) || is_nan(y.u)) { r.u = QNAN; return r.f; }
	if ((x.u & 0x7FFFFFFFUL) == INF) { r.u = (y.u & 0x7FFFFFFFUL) == INF ? QNAN : (sign | INF); return r.f; }
	if ((y.u & 0x7FFFFFFFUL) == INF) { r.u = sign; return r.f; }
	if ((y.u & 0x7FFFFFFFUL) == 0) { r.u = (x.u & 0x7FFFFFFFUL) == 0 ? QNAN : (sign | INF); return r.f; }
	if ((x.u & 0x7FFFFFFFUL) == 0) { r.u = sign; return r.f; }
	unpack(x.u, &ea, &ma); unpack(y.u, &eb, &mb);
	e = ea - eb + 127;
	if (ma < mb) { ma <<= 1; e--; }
	for (i = 0; i < 27; i++) { q <<= 1; if (ma >= mb) { ma -= mb; q |= 1; } ma <<= 1; }
	if (ma) { q |= 1; }
	r.u = pack(sign, e, q);
	return r.f;
}
float N(floatsisf)(s32 v)
{
	FU r; u32 sign = v < 0 ? 0x80000000UL : 0, m = v < 0 ? (u32)(-(v + 1)) + 1 : (u32)v; int e = 127 + 26;
	if (m == 0) { r.u = 0; return r.f; }
	while (m >= (1UL << 27)) { m = (m >> 1) | (m & 1); e++; }
	r.u = pack(sign, e, m);
	return r.f;
}
float N(floatunsisf)(u32 m)
{
	FU r; int e = 127 + 26;
	if (m == 0) { r.u = 0; return r.f; }
	while (m >= (1UL << 27)) { m = (m >> 1) | (m & 1); e++; }
	r.u = pack(0, e, m);
	return r.f;
}
s32 N(fixsfsi)(float a)
{
	FU x; int e; u32 m;
	x.f = a;
	if ((x.u & 0x7FFFFFFFUL) < 0x3F800000UL) { return 0; }         // below 1
	if (is_nan(x.u)) { return 0; }
	e = (int)((x.u >> 23) & 255) - 127; m = (x.u & 0x7FFFFFUL) | 0x800000UL;
	if (e >= 31) { return (x.u & 0x80000000UL) ? (s32)(-2147483647L - 1) : (s32)2147483647L; }
	m = e >= 23 ? m << (e - 23) : m >> (23 - e);
	return (x.u & 0x80000000UL) ? -(s32)m : (s32)m;
}
u32 N(fixunssfsi)(float a)
{
	FU x; int e; u32 m;
	x.f = a;
	if ((x.u & 0x80000000UL) || (x.u & 0x7FFFFFFFUL) < 0x3F800000UL || is_nan(x.u)) { return 0; }
	e = (int)((x.u >> 23) & 255) - 127; m = (x.u & 0x7FFFFFUL) | 0x800000UL;
	if (e >= 32) { return 0xFFFFFFFFUL; }
	return e >= 23 ? m << (e - 23) : m >> (23 - e);
}
// -1 below, 0 the same, 1 above (two numbers, neither a NaN)
static int cmp_u(u32 a, u32 b)
{
	u32 ma = a & 0x7FFFFFFFUL, mb = b & 0x7FFFFFFFUL; int na = (a >> 31) != 0, nb = (b >> 31) != 0;
	if (ma == 0 && mb == 0) { return 0; }
	if (na != nb) { return na ? -1 : 1; }
	if (ma == mb) { return 0; }
	return ((ma < mb) != na) ? -1 : 1;
}
int N(eqsf2)(float a, float b) { FU x, y; x.f = a; y.f = b; return (is_nan(x.u) || is_nan(y.u)) ? 1 : cmp_u(x.u, y.u); }
int N(nesf2)(float a, float b) { FU x, y; x.f = a; y.f = b; return (is_nan(x.u) || is_nan(y.u)) ? 1 : cmp_u(x.u, y.u); }
int N(ltsf2)(float a, float b) { FU x, y; x.f = a; y.f = b; return (is_nan(x.u) || is_nan(y.u)) ? 1 : cmp_u(x.u, y.u); }
int N(lesf2)(float a, float b) { FU x, y; x.f = a; y.f = b; return (is_nan(x.u) || is_nan(y.u)) ? 1 : cmp_u(x.u, y.u); }
int N(gtsf2)(float a, float b) { FU x, y; x.f = a; y.f = b; return (is_nan(x.u) || is_nan(y.u)) ? -1 : cmp_u(x.u, y.u); }
int N(gesf2)(float a, float b) { FU x, y; x.f = a; y.f = b; return (is_nan(x.u) || is_nan(y.u)) ? -1 : cmp_u(x.u, y.u); }
int N(unordsf2)(float a, float b) { FU x, y; x.f = a; y.f = b; return is_nan(x.u) || is_nan(y.u); }
float N(negsf2)(float a) { FU x; x.f = a; x.u ^= 0x80000000UL; return x.f; }

// ---------------------------------------------------------------- 32 bit remainders (the 68020
// divides in one instruction; the compiler asks for the remainder by name). The quotient is kept
// in a volatile so that the compiler does not turn this back into a remainder - a call of itself
#ifndef SF_TEST
s32 __modsi3(s32 a, s32 b) { volatile s32 q = a / b; return a - q * b; }
u32 __umodsi3(u32 a, u32 b) { volatile u32 q = a / b; return a - q * b; }
#endif
