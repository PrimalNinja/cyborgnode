// hf.c - a hardfile set (HARDFILE.md 1.8) in C. See hf.h. The parts, as in the C# they are ported from:
//   the generator (ZRng.cs): the system's own bytes, XOR a byte of a 64 bit pool, XOR five readers
//     walking real material (the hardfile image, the program's own file) - nothing made uniform
//   the rolling hash (ZRollingHash.cs, the reverse one): 4 strides, each the XOR of its bytes but the last
//   a ROM and its lookup (ZOSCII.cs): 128K loaded at most, the first 64K addressed
//   UNSIGNAL (Unsignal.cs): [4 addresses: offset low, offset high, prefix length, suffix length]
//     [prefix noise][2 bytes a byte: an address in the window][suffix noise]
//   the set (Hardfile.cs): envelope, indirected index records, blobs in whole units, first-fit free
//     space, dead records reused, growth in steps of noise, decoy writes, the mirror
// © 2026 Cyborg Unicorn Pty Ltd - UNINTELLIGENCE SOFTWARE LICENSE v1.2
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "hf.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;              // (32 bits or more: every use is masked)

// ---------------------------------------------------------------- the platform's part
#if defined(VCPC_AMIGA)
extern void ami_set_file_time(const char *path, long unix_seconds);
extern unsigned long ami_entropy(void);
static void port_file_time(const char *p, long when) { ami_set_file_time(p, when); }
static unsigned long port_entropy(void) { return ami_entropy(); }
#elif defined(VCPC_CNODE)   // <--- NEW (Cyborg Node: a file's time is its own to keep; no call for it)
extern unsigned long cn_entropy(void);   // <--- NEW
static void port_file_time(const char *p, long when) { (void)p; (void)when; }   // <--- NEW
static unsigned long port_entropy(void) { return cn_entropy(); }   // <--- NEW
#elif defined(_WIN32)
#include <sys/utime.h>
static void port_file_time(const char *p, long when) { struct _utimbuf t; t.actime = when; t.modtime = when; _utime(p, &t); }
static unsigned long port_entropy(void) { return (unsigned long)clock() ^ ((unsigned long)time(NULL) << 8); }
#else
#include <utime.h>
static void port_file_time(const char *p, long when) { struct utimbuf t; t.actime = when; t.modtime = when; utime(p, &t); }
static unsigned long port_entropy(void) { return (unsigned long)clock() ^ ((unsigned long)time(NULL) << 8); }
#endif

// the system's own generator: /dev/urandom where there is one, else the C library's, seeded from the clock
static u8 sys_buf[512]; static int sys_at = 512, sys_seeded = 0;
static int sys_byte(void)
{
	if (sys_at >= 512)
	{
		FILE *f = NULL; int got = 0, i;
#if !defined(VCPC_AMIGA) && !defined(_WIN32) && !defined(VCPC_CNODE)   // <--- CHANGED (Cyborg Node has no /dev/urandom)
		f = fopen("/dev/urandom", "rb");
#endif
		if (f) { got = (int)fread(sys_buf, 1, 512, f); fclose(f); }
		if (got < 512)
		{
			if (!sys_seeded) { srand((unsigned)(port_entropy() & 0x7FFFFFFFUL)); sys_seeded = 1; }
			for (i = got; i < 512; i++) { sys_buf[i] = (u8)((rand() >> 4) ^ (int)(port_entropy() & 255)); }
		}
		sys_at = 0;
	}
	return sys_buf[sys_at++];
}

// ---------------------------------------------------------------- the generator (ZRng)
#define RNG_CHUNK 1024
#define RNG_READERS 5
#define RNG_CAP (1024L * 1024L)
static u16 p0, p1, p2, p3;
static u8 *rng_mat = NULL; static long rng_matlen = 0; static int rng_chunks = 0;
static int *rng_order = NULL;
static int rng_place[RNG_READERS], rng_off[RNG_READERS], rng_stepa[RNG_READERS], rng_stepb[RNG_READERS], rng_useb[RNG_READERS];
static int rng_frompool = 0, rng_ready = 0, rng_stale = 1;

static u16 rol16(u16 v, int n) { return (u16)(((v << n) | (v >> (16 - n))) & 0xFFFF); }
static u16 swap16(u16 v) { return (u16)(((v << 8) | (v >> 8)) & 0xFFFF); }
static void rng_round(void)
{
	p0 = (u16)(p0 + p1); p1 = (u16)(rol16(p1, 5) ^ p0); p0 = swap16(p0);
	p2 = (u16)(p2 + p3); p3 = (u16)(rol16(p3, 4) ^ p2);
	p0 = (u16)(p0 + p3); p3 = (u16)(rol16(p3, 3) ^ p0);
	p2 = (u16)(p2 + p1); p1 = (u16)(rol16(p1, 7) ^ p2); p2 = swap16(p2);
}
static void rng_mix(int v) { p0 ^= (u16)(v & 0xFFFF); rng_round(); rng_round(); }
static int rng_pw(void) { rng_round(); return (p0 ^ p1 ^ p2 ^ p3) & 0xFFFF; }
static int rng_read(int r)
{
	int chunk = rng_order[rng_place[r]];
	int b = rng_mat[(long)chunk * RNG_CHUNK + rng_off[r]];
	int step = rng_useb[r] ? rng_stepb[r] : rng_stepa[r];
	int pos = rng_off[r] + step;
	rng_useb[r] = !rng_useb[r];
	if (pos >= RNG_CHUNK) { pos -= RNG_CHUNK; rng_place[r] = (rng_place[r] + 1) % rng_chunks; }
	else if (pos < 0) { pos += RNG_CHUNK; rng_place[r] = (rng_place[r] + rng_chunks - 1) % rng_chunks; }
	rng_off[r] = pos;
	return b;
}
static int rng_rb(void)
{
	int v = sys_byte(), r;
	rng_round();
	v ^= (p0 ^ p1 ^ p2 ^ p3);
	if (rng_chunks > 0) { for (r = 0; r < RNG_READERS; r++) { v ^= rng_read(r); } }
	return v & 0xFF;
}
// 0 to n-1 (0 if n is below 2): the material as it comes, wrapped to the range
static long rng_pick(long n)
{
	u32 v;
	if (n <= 1) { return 0; }
	if (rng_frompool) { v = (u32)rng_pw(); if (n > 65536L) { v = ((v << 16) | (u32)rng_pw()) & 0x7FFFFFFFUL; } }
	else if (n <= 256) { v = (u32)rng_rb(); }
	else if (n <= 65536L) { v = (u32)rng_rb() << 8; v |= (u32)rng_rb(); }
	else { v = (u32)(rng_rb() & 0x7F) << 24; v |= (u32)rng_rb() << 16; v |= (u32)rng_rb() << 8; v |= (u32)rng_rb(); }
	return (long)(v % (u32)n);
}
static void rng_reseed(void)
{
	int i, r;
	p0 ^= (u16)(port_entropy() & 0xFFFF);
	rng_round(); rng_round();
	if (rng_chunks < 1) { return; }
	rng_frompool = 1;
	for (i = 0; i < rng_chunks; i++) { rng_order[i] = i; }
	for (i = rng_chunks - 1; i >= 1; i--) { int j = (int)rng_pick(i + 1), t = rng_order[i]; rng_order[i] = rng_order[j]; rng_order[j] = t; }
	for (r = 0; r < RNG_READERS; r++)
	{
		int dir = (int)rng_pick(2) * 2 - 1;
		rng_place[r] = (int)rng_pick(rng_chunks);
		rng_off[r] = (int)rng_pick(RNG_CHUNK);
		rng_stepa[r] = dir * (2 + (int)rng_pick(99));
		rng_stepb[r] = dir * (2 + (int)rng_pick(99));
		rng_useb[r] = 0;
	}
	rng_frompool = 0;
}
void hf_rng_material(const u8 *data, long n)
{
	long take = n;
	u8 *m;
	if (!data || n < 1) { return; }
	if (rng_matlen + take > RNG_CAP) { take = RNG_CAP - rng_matlen; }
	if (take < 1) { return; }
	m = (u8 *)realloc(rng_mat, (size_t)(rng_matlen + take));
	if (!m) { return; }
	rng_mat = m; memcpy(rng_mat + rng_matlen, data, (size_t)take); rng_matlen += take; rng_stale = 1;
}
static void rng_begin(void)
{
	if (rng_ready && !rng_stale) { return; }
	if (!rng_ready)
	{
		u32 e = port_entropy();
		p0 = 3141; p1 = 5926; p2 = 5358; p3 = 9793;
		rng_mix((int)(e & 0xFFFF)); rng_mix((int)((e >> 16) & 0xFFFF)); rng_mix((int)((u32)time(NULL) & 0xFFFF)); rng_mix((int)(((u32)time(NULL) >> 16) & 0xFFFF));
		rng_ready = 1;
	}
	rng_chunks = (int)(rng_matlen / RNG_CHUNK);
	if (rng_chunks < RNG_READERS) { rng_chunks = 0; }           // (too little material: the system's bytes and the pool only)
	if (rng_chunks > 0)
	{
		int *o = (int *)realloc(rng_order, sizeof(int) * (size_t)rng_chunks);
		if (o) { rng_order = o; } else { rng_chunks = 0; }
	}
	rng_stale = 0;
	rng_reseed();
}
static void rng_bytes(u8 *b, long n) { long i; for (i = 0; i < n; i++) { b[i] = (u8)rng_rb(); } }

// ---------------------------------------------------------------- the rolling hash (reverse, 4 strides)
static u32 hash_bytes(const u8 *b, long n)
{
	u8 h[4]; int p; long i;
	if (!b || n < 1) { return 0; }
	for (p = 0; p < 4; p++)
	{
		u8 s = 0;
		for (i = p; i + 4 < n; i += 4) { s ^= b[i]; }             // every byte of the stride but its last
		h[p] = s;
	}
	return (u32)h[0] | ((u32)h[1] << 8) | ((u32)h[2] << 16) | ((u32)h[3] << 24);
}

// ---------------------------------------------------------------- a ROM
#define ROM_LOAD_MAX 131072L
struct HfRom { u8 *data; long size; u16 *addr; long start[257]; };

HfRom *hf_rom_bytes(const u8 *data, long n)
{
	HfRom *r; long hdr, i, c[256]; int v;
	if (!data || n < RNG_CHUNK * RNG_READERS) { return NULL; }
	if (n > ROM_LOAD_MAX) { n = ROM_LOAD_MAX; }
	r = (HfRom *)calloc(1, sizeof(HfRom));
	if (!r) { return NULL; }
	hdr = n > 65536L ? 65536L : n;
	r->data = (u8 *)malloc((size_t)n); r->addr = (u16 *)malloc(sizeof(u16) * (size_t)hdr);
	if (!r->data || !r->addr) { hf_rom_free(r); return NULL; }
	memcpy(r->data, data, (size_t)n); r->size = n;
	for (v = 0; v < 256; v++) { c[v] = 0; }
	for (i = 0; i < hdr; i++) { c[r->data[i]]++; }
	r->start[0] = 0;
	for (v = 0; v < 256; v++) { r->start[v + 1] = r->start[v] + c[v]; c[v] = r->start[v]; }
	for (i = 0; i < hdr; i++) { r->addr[c[r->data[i]]++] = (u16)i; }
	hf_rng_material(r->data, n);
	return r;
}
HfRom *hf_rom_load(const char *path)
{
	FILE *f = fopen(path, "rb"); u8 *b; long n; HfRom *r = NULL;
	if (!f) { return NULL; }
	b = (u8 *)malloc((size_t)ROM_LOAD_MAX);
	if (b) { n = (long)fread(b, 1, (size_t)ROM_LOAD_MAX, f); r = hf_rom_bytes(b, n); free(b); }
	fclose(f);
	return r;
}
void hf_rom_free(HfRom *r) { if (r) { free(r->data); free(r->addr); free(r); } }
int hf_rom_complete(const HfRom *r) { int v; if (!r) { return 0; } for (v = 0; v < 256; v++) { if (r->start[v + 1] == r->start[v]) { return 0; } } return 1; }
static long rom_count(const HfRom *r, int v) { return r->start[v + 1] - r->start[v]; }
static u16 rom_pick(const HfRom *r, int v) { return r->addr[r->start[v] + rng_pick(rom_count(r, v))]; }

// ---------------------------------------------------------------- UNSIGNAL
#define U_HEADER 8
#define U_REGIME_T1 66846L
static long u_pct2(long n) { return (n * 2) / 100; }
static long u_effective(long n) { return n < U_REGIME_T1 ? n - u_pct2(n) : 65536L; }
static long u_window(long n) { return n < U_REGIME_T1 ? u_pct2(n) : (n < 131072L ? 131072L - n - u_pct2(n) : 65536L); }
static long u_offset(int lo, int hi, long n) { long raw = (long)lo | ((long)hi << 8), max = u_window(n); return max <= 0 ? 0 : raw % (max + 1); }

static u8 *u_encode(const HfRom *rom, const u8 *in, long n, long *outn)
{
	int lo, hi, pre, suf, v; long off, eff, i, pos, c[256], st[257]; u16 *look; u8 *out;
	rng_begin(); rng_reseed();
	lo = (int)rng_pick(256); hi = (int)rng_pick(256); pre = (int)rng_pick(246) + 10; suf = (int)rng_pick(246) + 10;
	if (!rom_count(rom, lo) || !rom_count(rom, hi) || !rom_count(rom, pre) || !rom_count(rom, suf)) { return NULL; }
	off = u_offset(lo, hi, rom->size); eff = u_effective(rom->size);
	if (eff < 1 || off + eff > rom->size) { return NULL; }
	rng_reseed();
	out = (u8 *)malloc((size_t)(U_HEADER + pre + n * 2 + suf));
	look = (u16 *)malloc(sizeof(u16) * (size_t)eff);
	if (!out || !look) { free(out); free(look); return NULL; }
	{ u16 h; h = rom_pick(rom, lo); out[0] = (u8)(h & 255); out[1] = (u8)(h >> 8); h = rom_pick(rom, hi); out[2] = (u8)(h & 255); out[3] = (u8)(h >> 8);
	  h = rom_pick(rom, pre); out[4] = (u8)(h & 255); out[5] = (u8)(h >> 8); h = rom_pick(rom, suf); out[6] = (u8)(h & 255); out[7] = (u8)(h >> 8); }
	pos = U_HEADER;
	rng_bytes(out + pos, pre); pos += pre;
	for (v = 0; v < 256; v++) { c[v] = 0; }                       // the window's own lookup: addresses from the offset
	for (i = 0; i < eff; i++) { c[rom->data[off + i]]++; }
	st[0] = 0;
	for (v = 0; v < 256; v++) { st[v + 1] = st[v] + c[v]; c[v] = st[v]; }
	for (i = 0; i < eff; i++) { look[c[rom->data[off + i]]++] = (u16)i; }
	for (i = 0; i < n; i++)
	{
		long cnt = st[in[i] + 1] - st[in[i]]; u16 a;
		if (cnt < 1) { free(out); free(look); return NULL; }      // (a ROM without that byte value in its window: nothing is written)
		a = look[st[in[i]] + rng_pick(cnt)];
		out[pos++] = (u8)(a & 255); out[pos++] = (u8)(a >> 8);
	}
	rng_bytes(out + pos, suf); pos += suf;
	free(look);
	*outn = pos;
	return out;
}
// a decode never refuses: every address is used as read, a short input decodes to nothing
static u8 *u_decode(const HfRom *rom, const u8 *in, long n, long *outn)
{
	long a[4], off, eff, dsize, slots, i; int k, pre, suf; u8 *out;
	*outn = 0;
	if (rom->size < 1) { return NULL; }
	if (n < U_HEADER) { return (u8 *)calloc(1, 1); }
	for (k = 0; k < 4; k++) { a[k] = ((long)in[k * 2] | ((long)in[k * 2 + 1] << 8)) % rom->size; }
	off = u_offset(rom->data[a[0]], rom->data[a[1]], rom->size);
	pre = rom->data[a[2]]; suf = rom->data[a[3]];
	dsize = n - U_HEADER - pre - suf; slots = dsize > 0 ? dsize / 2 : 0;
	eff = u_effective(rom->size); if (eff < 1) { eff = 1; }
	out = (u8 *)malloc((size_t)(slots > 0 ? slots : 1));
	if (!out) { return NULL; }
	for (i = 0; i < slots; i++)
	{
		long ad = (long)in[U_HEADER + pre + i * 2] | ((long)in[U_HEADER + pre + i * 2 + 1] << 8);
		out[i] = rom->data[(off + (ad % eff)) % rom->size];
	}
	*outn = slots;
	return out;
}
// the codec: 0 ROMs as given, else the chain (encode first to last, decode last to first). A fresh malloc either way
static u8 *codec_encode(const HfCodec *c, const u8 *in, long n, long *outn)
{
	u8 *cur = (u8 *)malloc((size_t)(n > 0 ? n : 1)); long curn = n; int i;
	if (!cur) { return NULL; }
	if (n > 0) { memcpy(cur, in, (size_t)n); }
	for (i = 0; c && i < c->nroms && cur; i++) { long nn = 0; u8 *nx = u_encode(c->roms[i], cur, curn, &nn); free(cur); cur = nx; curn = nn; }
	*outn = curn;
	return cur;
}
static u8 *codec_decode(const HfCodec *c, const u8 *in, long n, long *outn)
{
	u8 *cur = (u8 *)malloc((size_t)(n > 0 ? n : 1)); long curn = n; int i;
	if (!cur) { return NULL; }
	if (n > 0) { memcpy(cur, in, (size_t)n); }
	for (i = c ? c->nroms - 1 : -1; i >= 0 && cur; i--) { long nn = 0; u8 *nx = u_decode(c->roms[i], cur, curn, &nn); free(cur); cur = nx; curn = nn; }
	*outn = curn;
	return cur;
}

// ---------------------------------------------------------------- the set
#define FLAG_LIVE 1
#define FLAG_DEAD 0
#define FLAG_MARKEDOUT 2
#define INDEX_MIN 65536L
#define ENVELOPE_HEADER 8
#define ENVELOPE_BLOCK 60
#define PREFIX_MIN 8
#define PREFIX_MAX 2048
#define SUFFIX_MIN 48
#define SUFFIX_MAX 4096
#define DECOY_MIN 3
#define DECOY_MAX 7
#define DECOY_SPAN 4096
#define PLAIN 38                        // 4 + 4 + 8 + 4 + 8 + 4 + 4 + 2

typedef struct { u32 next, child, data, meta, size, blob, chain; int flag; int big; u8 plain[PLAIN]; } Rec;
typedef struct { long at, len; } Extent;

struct Hf
{
	FILE *d, *i, *m;                    // data, index, mirror
	char pd[1024], pi[1024], pm[1024];
	long dlen, ilen;
	u8 *ix;                             // the index file, whole, in memory (written through to both files)
	HfRom *img;
	long growth, unit;
	long dpre, dsuf, ipre, isuf;
	u8 guid[16];
	long written, written_read;
	int ro;
	long nrec;
	Extent *fr; long nfr, cfr;
	long *frec; long nfrec, cfrec;
	char err[96];
};

static void set_err(Hf *h, const char *s) { size_t n = strlen(s); if (n > sizeof h->err - 1) { n = sizeof h->err - 1; } memcpy(h->err, s, n); h->err[n] = 0; }
const char *hf_error(const Hf *h) { return h ? h->err : "no set"; }
long hf_last_written(const Hf *h) { return h->written; }
long hf_data_length(const Hf *h) { return h->dlen; }
long hf_free_bytes(const Hf *h) { long i, n = 0; for (i = 0; i < h->nfr; i++) { n += h->fr[i].len; } return n; }
static long now_s(void) { return (long)time(NULL); }
static long round_up(const Hf *h, long n) { return ((n + h->unit - 1) / h->unit) * h->unit; }
static long normalise_unit(long u) { long x = 256; while (x < u && x < 65536L) { x *= 2; } return x; }
static long index_size_for(long dsize) { long s = dsize / 100; if (s < INDEX_MIN) { s = INDEX_MIN; } return (s / HF_RECORD_SIZE) * HF_RECORD_SIZE; }
static long file_len(FILE *f) { long n; fseek(f, 0, SEEK_END); n = ftell(f); return n < 0 ? 0 : n; }

static int data_write(Hf *h, long at, const u8 *b, long n)
{
	if (n < 1) { return 1; }
	if (fseek(h->d, at, SEEK_SET) != 0 || (long)fwrite(b, 1, (size_t)n, h->d) != n) { return 0; }
	if (at + n > h->dlen) { h->dlen = at + n; }
	return 1;
}
// the index: the primary first; only when that succeeded the same bytes to the mirror
static int index_write(Hf *h, long at, const u8 *b, long n)
{
	if (n < 1) { return 1; }
	if (at + n > h->ilen)
	{
		u8 *x = (u8 *)realloc(h->ix, (size_t)(at + n));
		if (!x) { return 0; }
		h->ix = x; h->ilen = at + n;
	}
	memcpy(h->ix + at, b, (size_t)n);
	if (fseek(h->i, at, SEEK_SET) != 0 || (long)fwrite(b, 1, (size_t)n, h->i) != n) { return 0; }
	if (h->m && fseek(h->m, at, SEEK_SET) == 0) { fwrite(b, 1, (size_t)n, h->m); }
	return 1;
}
static void flush_all(Hf *h) { fflush(h->d); fflush(h->i); if (h->m) { fflush(h->m); } }
static u8 *data_read(Hf *h, long at, long n)
{
	u8 *b;
	if (at < 0 || n < 0 || at + n > h->dlen) { return NULL; }
	b = (u8 *)malloc((size_t)(n > 0 ? n : 1));
	if (!b) { return NULL; }
	if (n > 0 && (fseek(h->d, at, SEEK_SET) != 0 || (long)fread(b, 1, (size_t)n, h->d) != n)) { free(b); return NULL; }
	return b;
}
static int fill_noise(Hf *h, int index, long from, long count)
{
	static u8 noise[4096]; long left = count, pos = from;
	while (left > 0)
	{
		long chunk = left < (long)sizeof noise ? left : (long)sizeof noise;
		rng_bytes(noise, chunk);
		if (!(index ? index_write(h, pos, noise, chunk) : data_write(h, pos, noise, chunk))) { return 0; }
		left -= chunk; pos += chunk;
	}
	return 1;
}

// a number as addresses: for each byte, a random place in the image holding it, low byte first
static int write_number(Hf *h, u8 *out, int at, u32 v, int bytes)
{
	int i;
	for (i = 0; i < bytes; i++)
	{
		int by = i < 4 ? (int)((v >> (8 * i)) & 255) : 0; u16 a;
		if (!rom_count(h->img, by)) { return 0; }
		a = rom_pick(h->img, by);
		out[at + i * 2] = (u8)(a & 255); out[at + i * 2 + 1] = (u8)(a >> 8);
	}
	return 1;
}
static int read_byte_at(const Hf *h, const u8 *in, int at)
{
	long a = (long)in[at] | ((long)in[at + 1] << 8);
	return a < h->img->size ? h->img->data[a] : 0;
}
static u32 read_number(const Hf *h, const u8 *in, int at, int bytes)
{
	u32 v = 0; int i;
	for (i = 0; i < bytes && i < 4; i++) { v |= (u32)read_byte_at(h, in, at + i * 2) << (8 * i); }
	return v;
}

static void rec_plain(Rec *r)
{
	u8 *p = r->plain; int i;
	for (i = 0; i < 4; i++) { p[i] = (u8)(r->next >> (8 * i)); p[4 + i] = (u8)(r->child >> (8 * i)); p[8 + i] = (u8)(r->data >> (8 * i)); p[12 + i] = 0;
		p[16 + i] = (u8)(r->meta >> (8 * i)); p[20 + i] = (u8)(r->size >> (8 * i)); p[24 + i] = 0; p[28 + i] = (u8)(r->blob >> (8 * i)); p[32 + i] = (u8)(r->chain >> (8 * i)); }
	p[36] = (u8)(r->flag & 255); p[37] = (u8)((r->flag >> 8) & 255);
}
static void rec_from_plain(Rec *r)
{
	const u8 *p = r->plain;
#define L4(o) ((u32)p[o] | ((u32)p[(o) + 1] << 8) | ((u32)p[(o) + 2] << 16) | ((u32)p[(o) + 3] << 24))
	r->next = L4(0); r->child = L4(4); r->data = L4(8); r->meta = L4(16); r->size = L4(20); r->blob = L4(28); r->chain = L4(32);
	r->flag = p[36] | (p[37] << 8);
	r->big = (L4(12) != 0) || (L4(24) != 0) || (r->data & 0x80000000UL) || (r->size & 0x80000000UL) || (r->meta & 0x80000000UL);
#undef L4
}
static int rec_encode(Hf *h, Rec *r, int fresh, u8 *out)
{
	int i; u32 hs;
	if (fresh) { rec_plain(r); }
	hs = hash_bytes(r->plain, PLAIN);
	for (i = 0; i < PLAIN; i++) { if (!write_number(h, out, i * 2, r->plain[i], 1)) { return 0; } }
	return write_number(h, out, 76, hs, 4);
}
static int rec_decode(const Hf *h, const u8 *in, Rec *r)
{
	int i;
	for (i = 0; i < PLAIN; i++) { r->plain[i] = (u8)read_byte_at(h, in, i * 2); }
	rec_from_plain(r);
	return read_number(h, in, 76, 4) == hash_bytes(r->plain, PLAIN);
}
static int rec_valid(const Hf *h, const Rec *r)
{
	long recs = (h->ilen - h->ipre - h->isuf) / HF_RECORD_SIZE;
	if (r->flag == FLAG_DEAD) { return 1; }
	if (r->big) { return 0; }
	if ((long)r->next >= recs || (long)r->child >= recs) { return 0; }
	if ((long)r->data > h->dlen || (long)r->meta > h->dlen - (long)r->data) { return 0; }
	return (long)r->size <= h->dlen - (long)r->data - (long)r->meta;
}
static int rec_write(Hf *h, long n, Rec *r)
{
	u8 out[HF_RECORD_SIZE];
	if (!rec_encode(h, r, 1, out)) { set_err(h, "the hardfile image lacks a byte value a record needs"); return 0; }
	return index_write(h, h->ipre + n * HF_RECORD_SIZE, out, HF_RECORD_SIZE);
}
// a record: the index's copy, then the mirror's when that one fails its hash
static int rec_read(Hf *h, long n, Rec *r)
{
	long at = h->ipre + n * HF_RECORD_SIZE; u8 b[HF_RECORD_SIZE];
	if (n < 0 || at + HF_RECORD_SIZE > h->ilen - h->isuf) { return 0; }
	if (rec_decode(h, h->ix + at, r)) { return rec_valid(h, r); }
	if (h->m && fseek(h->m, at, SEEK_SET) == 0 && fread(b, 1, HF_RECORD_SIZE, h->m) == HF_RECORD_SIZE && rec_decode(h, b, r)) { return rec_valid(h, r); }
	return 0;
}
// a dead record is flagged dead and otherwise random: it carries nothing of the node it was
static void rec_dead(Rec *r)
{
	int i;
	for (i = 0; i < PLAIN - 2; i++) { r->plain[i] = (u8)rng_rb(); }
	r->plain[36] = 0; r->plain[37] = 0;
	rec_from_plain(r);
}
static int rec_write_dead(Hf *h, long n)
{
	Rec r; u8 out[HF_RECORD_SIZE];
	rec_dead(&r);
	if (!rec_encode(h, &r, 0, out)) { return 0; }
	return index_write(h, h->ipre + n * HF_RECORD_SIZE, out, HF_RECORD_SIZE);
}

// --- the envelope
static int envelope_write(Hf *h, int index, long prefix, long suffix)
{
	u8 head[ENVELOPE_HEADER], plain[30], block[ENVELOPE_BLOCK]; long code = h->unit / 256, len = index ? h->ilen : h->dlen; u32 hs; int b;
	if (!write_number(h, head, 0, (u32)prefix, 2) || !write_number(h, head, 4, (u32)suffix, 2)) { set_err(h, "the hardfile image lacks a byte value the envelope needs"); return 0; }
	if (!(index ? index_write(h, 0, head, ENVELOPE_HEADER) : data_write(h, 0, head, ENVELOPE_HEADER))) { return 0; }
	memcpy(plain, h->guid, 16);
	plain[16] = (u8)(code & 255); plain[17] = (u8)((code >> 8) & 255);
	for (b = 0; b < 4; b++) { plain[18 + b] = (u8)(((u32)h->written >> (8 * b)) & 255); plain[22 + b] = 0; }
	hs = hash_bytes(plain, 26);
	for (b = 0; b < 4; b++) { plain[26 + b] = (u8)((hs >> (8 * b)) & 255); }
	for (b = 0; b < 30; b++) { if (!write_number(h, block, b * 2, plain[b], 1)) { set_err(h, "the hardfile image lacks a byte value the envelope needs"); return 0; } }
	return index ? index_write(h, len - suffix, block, ENVELOPE_BLOCK) : data_write(h, len - suffix, block, ENVELOPE_BLOCK);
}
// one file's envelope: 1 and its guid when the header and the block read under this image
static int envelope_read(Hf *h, FILE *f, long len, u8 *guid, long *prefix, long *suffix, long *unit)
{
	u8 head[ENVELOPE_HEADER], block[ENVELOPE_BLOCK], hashed[26]; long p, s; int b;
	if (len < ENVELOPE_HEADER || fseek(f, 0, SEEK_SET) != 0 || fread(head, 1, ENVELOPE_HEADER, f) != ENVELOPE_HEADER) { return 0; }
	p = (long)read_number(h, head, 0, 2); s = (long)read_number(h, head, 4, 2);
	if (p < PREFIX_MIN || p > PREFIX_MAX || s < SUFFIX_MIN || s > SUFFIX_MAX || p + s >= len) { return 0; }
	if (fseek(f, len - s, SEEK_SET) != 0 || fread(block, 1, ENVELOPE_BLOCK, f) != ENVELOPE_BLOCK) { return 0; }
	for (b = 0; b < 26; b++) { hashed[b] = (u8)read_byte_at(h, block, b * 2); }
	if (read_number(h, block, 52, 4) != hash_bytes(hashed, 26)) { return 0; }
	memcpy(guid, hashed, 16);
	*prefix = p; *suffix = s;
	if (unit) { *unit = (long)(hashed[16] | (hashed[17] << 8)) * 256; }
	h->written_read = (long)((u32)hashed[18] | ((u32)hashed[19] << 8) | ((u32)hashed[20] << 16) | ((u32)(hashed[21] & 0x7F) << 24));
	return 1;
}
static void envelope_stamp(Hf *h) { envelope_write(h, 0, h->dpre, h->dsuf); envelope_write(h, 1, h->ipre, h->isuf); }

// --- free space (the data file) and free records (the index)
static int free_insert(Hf *h, long pos, long at, long len)
{
	if (h->nfr >= h->cfr) { long c = h->cfr ? h->cfr * 2 : 64; Extent *x = (Extent *)realloc(h->fr, sizeof(Extent) * (size_t)c); if (!x) { return 0; } h->fr = x; h->cfr = c; }
	memmove(h->fr + pos + 1, h->fr + pos, sizeof(Extent) * (size_t)(h->nfr - pos));
	h->fr[pos].at = at; h->fr[pos].len = len; h->nfr++;
	return 1;
}
static void free_remove(Hf *h, long pos) { memmove(h->fr + pos, h->fr + pos + 1, sizeof(Extent) * (size_t)(h->nfr - pos - 1)); h->nfr--; }
static void free_add(Hf *h, long at, long len)
{
	long pos = 0;
	if (len <= 0) { return; }
	while (pos < h->nfr && h->fr[pos].at < at) { pos++; }
	if (!free_insert(h, pos, at, len)) { return; }
	if (pos + 1 < h->nfr && h->fr[pos].at + h->fr[pos].len == h->fr[pos + 1].at) { h->fr[pos].len += h->fr[pos + 1].len; free_remove(h, pos + 1); }
	if (pos > 0 && h->fr[pos - 1].at + h->fr[pos - 1].len == h->fr[pos].at) { h->fr[pos - 1].len += h->fr[pos].len; free_remove(h, pos); }
}
// a file grown by whole steps of noise, its suffix block moved to a fresh random-length suffix at the new end
static int grow_file(Hf *h, int index, long needed)
{
	long step, oldlen, oldsuf, growto, newsuf;
	if (h->growth <= 0) { return 0; }
	step = index ? index_size_for(h->growth) : h->growth;
	oldlen = index ? h->ilen : h->dlen; oldsuf = index ? h->isuf : h->dsuf;
	growto = oldlen;
	while (growto < needed + SUFFIX_MAX) { growto += step; if (growto < 0) { return 0; } }
	if (!fill_noise(h, index, oldlen - oldsuf, growto - (oldlen - oldsuf))) { return 0; }      // (the old suffix region becomes noise too)
	newsuf = SUFFIX_MIN + rng_pick(SUFFIX_MAX - SUFFIX_MIN + 1);
	if (index) { h->isuf = newsuf; return envelope_write(h, 1, h->ipre, newsuf); }
	h->dsuf = newsuf;
	if (!envelope_write(h, 0, h->dpre, newsuf)) { return 0; }
	free_add(h, oldlen - oldsuf, (growto - newsuf) - (oldlen - oldsuf));
	return 1;
}
// first fit; the data file grows when nothing fits (growth above 0); -1 when full
static long free_take(Hf *h, long len)
{
	long i;
	for (i = 0; i < h->nfr; i++)
	{
		if (h->fr[i].len >= len)
		{
			long at = h->fr[i].at;
			h->fr[i].at += len; h->fr[i].len -= len;
			if (h->fr[i].len == 0) { free_remove(h, i); }
			return at;
		}
	}
	if (h->growth > 0 && grow_file(h, 0, h->dlen + len)) { return free_take(h, len); }
	return -1;
}
static int frec_push(Hf *h, long n)
{
	if (h->nfrec >= h->cfrec) { long c = h->cfrec ? h->cfrec * 2 : 64; long *x = (long *)realloc(h->frec, sizeof(long) * (size_t)c); if (!x) { return 0; } h->frec = x; h->cfrec = c; }
	h->frec[h->nfrec++] = n;
	return 1;
}
static long record_take(Hf *h)
{
	long n; int fits;
	if (h->nfrec > 0) { return h->frec[--h->nfrec]; }
	n = h->nrec;
	fits = h->ipre + (n + 1) * HF_RECORD_SIZE <= h->ilen - h->isuf;
	if (!fits) { fits = grow_file(h, 1, h->ipre + (n + 1) * HF_RECORD_SIZE); }
	if (!fits) { return -1; }
	h->nrec = n + 1;
	return n;
}
static int cmp_extent(const void *a, const void *b) { long x = ((const Extent *)a)->at, y = ((const Extent *)b)->at; if (x < y) { return -1; } if (x > y) { return 1; } return 0; }
// records are never removed, so the index in use is the run of records that read; the free space is
// everything a live (or marked out) record does not cover
static int rebuild_free(Hf *h)
{
	long max = (h->ilen - h->ipre - h->isuf) / HF_RECORD_SIZE, n, count = 0, nlive = 0, clive = 256, pos, end;
	Extent *live = (Extent *)malloc(sizeof(Extent) * (size_t)clive);
	if (!live) { return 0; }
	h->nfrec = 0; h->nfr = 0;
	for (n = 0; n < max; n++)
	{
		Rec r;
		if (!rec_read(h, n, &r)) { break; }
		if (r.flag == FLAG_DEAD) { if (n > 0) { frec_push(h, n); } }
		else
		{
			if (nlive >= clive) { Extent *x; clive *= 2; x = (Extent *)realloc(live, sizeof(Extent) * (size_t)clive); if (!x) { free(live); return 0; } live = x; }
			live[nlive].at = (long)r.data; live[nlive].len = round_up(h, (long)(r.meta + r.size)); nlive++;
		}
		count = n + 1;
	}
	h->nrec = count > 1 ? count : 1;
	qsort(live, (size_t)nlive, sizeof(Extent), cmp_extent);
	pos = h->dpre; end = h->dlen - h->dsuf;
	for (n = 0; n < nlive; n++)
	{
		if (live[n].at > pos) { free_add(h, pos, live[n].at - pos); }
		if (live[n].at + live[n].len > pos) { pos = live[n].at + live[n].len; }
	}
	if (end > pos) { free_add(h, pos, end - pos); }
	free(live);
	return 1;
}

// --- a change: the time taken, the envelope stamped on a third of them, decoys with every one
static void decoy_writes(Hf *h)
{
	int count = DECOY_MIN + (int)rng_pick(DECOY_MAX - DECOY_MIN + 1), i;
	for (i = 0; i < count; i++)
	{
		if (h->nfr > 0)
		{
			Extent e = h->fr[rng_pick(h->nfr)];
			long len = 1 + rng_pick(DECOY_SPAN), at;
			if (len > e.len) { len = e.len; }
			at = e.at + (e.len > len ? rng_pick(e.len - len + 1) : 0);
			fill_noise(h, 0, at, len);
		}
		if (h->nfrec > 0) { rec_write_dead(h, h->frec[rng_pick(h->nfrec)]); }
	}
}
static void touch(Hf *h)
{
	h->written = now_s();
	if (rng_pick(3) == 0) { envelope_stamp(h); }
	decoy_writes(h);
}

// --- hashes over the tree
static u32 chain_hash(Hf *h, long first)
{
	long child = first, n = 0, cap = 64, guard = 0; u8 *b = (u8 *)malloc((size_t)cap * 4); u32 hs; Rec c;
	if (!b) { return 0; }
	while (child > 0 && guard < 10000000L)
	{
		if (n >= cap) { u8 *x; cap *= 2; x = (u8 *)realloc(b, (size_t)cap * 4); if (!x) { free(b); return 0; } b = x; }
		b[n * 4] = (u8)(child & 255); b[n * 4 + 1] = (u8)((child >> 8) & 255); b[n * 4 + 2] = (u8)((child >> 16) & 255); b[n * 4 + 3] = (u8)((child >> 24) & 255); n++;
		child = rec_read(h, child, &c) ? (long)c.next : 0;
		guard++;
	}
	hs = hash_bytes(b, n * 4);
	free(b);
	return hs;
}
// a node's blob (meta and content as stored), when its rolling hash matches the record
static u8 *blob_read(Hf *h, const Rec *r)
{
	long len = (long)(r->meta + r->size); u8 *b = data_read(h, (long)r->data, len);
	if (b && hash_bytes(b, len) != r->blob) { free(b); b = NULL; }
	return b;
}

// --- the meta block: kind LF created LF modified LF length LF name
static long meta_make(const HfEntry *e, u8 *out)
{
	return (long)sprintf((char *)out, "%s\n%ld\n%ld\n%ld\n%s", e->folder ? "D" : "F", e->created, e->modified, e->length, e->name);
}
static int meta_number(const u8 **p, const u8 *end, long *v)
{
	const u8 *s = *p; long n = 0; int neg = 0, digits = 0;
	if (s < end && *s == '-') { neg = 1; s++; }
	while (s < end && *s >= '0' && *s <= '9') { n = n * 10 + (*s - '0'); s++; digits++; }
	if (!digits || s >= end || *s != '\n') { return 0; }
	*v = neg ? -n : n; *p = s + 1;
	return 1;
}
static int meta_parse(const u8 *b, long n, HfEntry *e)
{
	const u8 *p = b, *end = b + n; long l;
	if (n < 2 || (b[0] != 'D' && b[0] != 'F') || b[1] != '\n') { return 0; }
	e->folder = b[0] == 'D'; p += 2;
	if (!meta_number(&p, end, &e->created) || !meta_number(&p, end, &e->modified) || !meta_number(&p, end, &e->length)) { return 0; }
	l = (long)(end - p);
	if (l > HF_NAME_MAX - 1) { return 0; }
	memcpy(e->name, p, (size_t)l); e->name[l] = 0;
	return 1;
}
static int meta_of(Hf *h, long node, const Rec *r, const HfCodec *codec, HfEntry *e)
{
	u8 *blob, *plain; long pn = 0; int ok = 0; HfCodec own;
	if (r->flag == FLAG_MARKEDOUT) { return 0; }
	blob = blob_read(h, r);
	if (!blob) { return 0; }
	own.nroms = 1; own.roms[0] = h->img;
	plain = codec_decode(node == 0 ? &own : codec, blob, (long)r->meta, &pn);
	if (plain) { ok = meta_parse(plain, pn, e); free(plain); }
	free(blob);
	return ok;
}

// --- the tree
static int split_path(const char *path, char parts[16][HF_NAME_MAX])
{
	int n = 0, k = 0; const char *c;
	for (c = path ? path : ""; ; c++)
	{
		if (*c == '/' || *c == '\\' || *c == 0) { if (k > 0) { parts[n][k] = 0; n++; k = 0; } if (*c == 0 || n >= 16) { break; } }
		else if (k < HF_NAME_MAX - 1) { parts[n][k++] = *c; }
	}
	return n;
}
static long find_child(Hf *h, long parent, const char *name, const HfCodec *codec)
{
	Rec p, c; long child; HfEntry e; char num[24];
	if (parent < 0 || !rec_read(h, parent, &p)) { return -1; }
	child = (long)p.child;
	while (child > 0)
	{
		if (!rec_read(h, child, &c)) { return -1; }
		if (meta_of(h, child, &c, codec, &e)) { if (strcmp(e.name, name) == 0) { return child; } }
		else { sprintf(num, "#%ld", child); if (strcmp(num, name) == 0) { return child; } }   // unreadable: by its record number
		child = (long)c.next;
	}
	return -1;
}
long hf_find(Hf *h, const char *path, const HfCodec *codec)
{
	static char parts[16][HF_NAME_MAX]; int n = split_path(path, parts), i; long node = 0;
	for (i = 0; node >= 0 && i < n; i++) { node = find_child(h, node, parts[i], codec); }
	return node;
}
int hf_exists(Hf *h, const char *path, const HfCodec *codec) { return hf_find(h, path, codec) >= 0; }

int hf_list_at(Hf *h, long folder, const HfCodec *codec, HfEntry **out)
{
	Rec f, c; long child, n = 0, cap = 32; HfEntry *l;
	*out = NULL;
	if (folder < 0 || !rec_read(h, folder, &f)) { return -1; }
	l = (HfEntry *)malloc(sizeof(HfEntry) * (size_t)cap);
	if (!l) { return -1; }
	child = (long)f.child;
	while (child > 0)
	{
		if (!rec_read(h, child, &c)) { break; }
		if (n >= cap) { HfEntry *x; cap *= 2; x = (HfEntry *)realloc(l, sizeof(HfEntry) * (size_t)cap); if (!x) { break; } l = x; }
		memset(&l[n], 0, sizeof(HfEntry));
		if (!meta_of(h, child, &c, codec, &l[n]))
		{
			sprintf(l[n].name, "#%ld", child); l[n].folder = c.child > 0; l[n].length = (long)c.size; l[n].unreadable = 1;
		}
		l[n].record = child; l[n].markedout = c.flag == FLAG_MARKEDOUT;
		n++;
		child = (long)c.next;
	}
	*out = l;
	return (int)n;
}
int hf_list(Hf *h, const char *folder, const HfCodec *codec, HfEntry **out) { return hf_list_at(h, hf_find(h, folder, codec), codec, out); }

static int link_last_child(Hf *h, long parent, long node)
{
	Rec p, l; long last;
	if (!rec_read(h, parent, &p)) { return 0; }
	if (p.child == 0) { p.child = (u32)node; }
	else
	{
		last = (long)p.child;
		if (!rec_read(h, last, &l)) { return 0; }
		while (l.next > 0) { last = (long)l.next; if (!rec_read(h, last, &l)) { return 0; } }
		l.next = (u32)node;
		if (!rec_write(h, last, &l)) { return 0; }
	}
	p.chain = chain_hash(h, (long)p.child);
	return rec_write(h, parent, &p);
}
static long append_encoded(Hf *h, long parent, const u8 *meta, long mn, const u8 *data, long dn)
{
	long need = mn + dn, at, rec; u8 *blob; Rec r;
	at = free_take(h, round_up(h, need));
	if (at < 0) { set_err(h, "hardfile full"); return -1; }
	rec = record_take(h);
	if (rec < 0) { set_err(h, "index full"); free_add(h, at, round_up(h, need)); return -1; }
	blob = (u8 *)malloc((size_t)(need > 0 ? need : 1));
	if (!blob) { set_err(h, "no memory"); free_add(h, at, round_up(h, need)); frec_push(h, rec); return -1; }
	memcpy(blob, meta, (size_t)mn); if (dn > 0) { memcpy(blob + mn, data, (size_t)dn); }
	memset(&r, 0, sizeof r);
	r.flag = FLAG_LIVE; r.data = (u32)at; r.meta = (u32)mn; r.size = (u32)dn; r.blob = hash_bytes(blob, need); r.chain = 0;
	if (!data_write(h, at, blob, need) || !rec_write(h, rec, &r) || !link_last_child(h, parent, rec)) { free(blob); set_err(h, "a write failed"); return -1; }
	free(blob);
	touch(h);
	flush_all(h);
	return rec;
}
static void wipe_subtree(Hf *h, long node)
{
	Rec n, c; long child, next;
	if (!rec_read(h, node, &n)) { return; }
	child = (long)n.child;
	while (child > 0) { next = rec_read(h, child, &c) ? (long)c.next : 0; wipe_subtree(h, child); child = next; }
	fill_noise(h, 0, (long)n.data, (long)(n.meta + n.size));
	rec_write_dead(h, node);
	if (n.flag != FLAG_DEAD) { free_add(h, (long)n.data, round_up(h, (long)(n.meta + n.size))); }
	frec_push(h, node);
}
int hf_delete_at(Hf *h, long parent, long node)
{
	Rec n, p, prev; long at;
	if (h->ro) { set_err(h, "read-only"); return 0; }
	if (node <= 0 || !rec_read(h, node, &n) || !rec_read(h, parent, &p)) { return 0; }
	if ((long)p.child == node) { p.child = n.next; }
	else
	{
		at = (long)p.child;
		if (!rec_read(h, at, &prev)) { return 0; }
		while ((long)prev.next != node && prev.next > 0) { at = (long)prev.next; if (!rec_read(h, at, &prev)) { return 0; } }
		if ((long)prev.next != node) { return 0; }
		prev.next = n.next;
		rec_write(h, at, &prev);
	}
	wipe_subtree(h, node);
	p.chain = chain_hash(h, (long)p.child);
	rec_write(h, parent, &p);
	touch(h);
	flush_all(h);
	return 1;
}
long hf_put_at(Hf *h, long parent, const char *name, int folder, const u8 *bytes, long n, const HfCodec *codec)
{
	HfEntry e; u8 plain[HF_NAME_MAX + 64], *meta, *data = NULL; long pn, mn = 0, dn = 0, rec;
	if (h->ro) { set_err(h, "read-only"); return -1; }
	if (!name || !name[0] || strlen(name) > HF_NAME_MAX - 1 || strchr(name, '\n')) { set_err(h, "a name it cannot hold"); return -1; }
	memset(&e, 0, sizeof e);
	strcpy(e.name, name); e.folder = folder; e.created = now_s(); e.modified = e.created; e.length = folder ? 0 : n;
	pn = meta_make(&e, plain);
	meta = codec_encode(codec, plain, pn, &mn);
	if (!folder && bytes) { data = codec_encode(codec, bytes, n, &dn); }
	if (!meta || (!folder && bytes && !data)) { free(meta); free(data); set_err(h, "codec failed"); return -1; }
	rec = append_encoded(h, parent, meta, mn, data, dn);
	free(meta); free(data);
	return rec;
}
int hf_mkdir(Hf *h, const char *path, const HfCodec *codec)
{
	static char parts[16][HF_NAME_MAX]; int n, i; long parent = 0, found;
	if (h->ro) { set_err(h, "read-only"); return 0; }
	n = split_path(path, parts);
	for (i = 0; i < n; i++)
	{
		found = find_child(h, parent, parts[i], codec);
		if (found < 0) { char nm[HF_NAME_MAX]; strcpy(nm, parts[i]); found = hf_put_at(h, parent, nm, 1, NULL, 0, codec); n = split_path(path, parts); }
		if (found < 0) { return 0; }
		parent = found;
	}
	return 1;
}
int hf_put(Hf *h, const char *path, const u8 *bytes, long n, const HfCodec *codec)
{
	static char parts[16][HF_NAME_MAX]; char folder[1024], name[HF_NAME_MAX]; int np, i; long parent, old; size_t l = 0;
	if (h->ro) { set_err(h, "read-only"); return 0; }
	np = split_path(path, parts);
	if (np < 1 || !bytes) { return 0; }
	folder[0] = 0;
	for (i = 0; i < np - 1; i++) { size_t pl = strlen(parts[i]); if (l + pl + 2 > sizeof folder) { return 0; } memcpy(folder + l, parts[i], pl); l += pl; folder[l++] = '/'; folder[l] = 0; }
	strcpy(name, parts[np - 1]);
	if (!hf_mkdir(h, folder, codec)) { return 0; }
	parent = hf_find(h, folder, codec);
	if (parent < 0) { return 0; }
	old = find_child(h, parent, name, codec);
	if (old >= 0) { hf_delete_at(h, parent, old); }
	return hf_put_at(h, parent, name, 0, bytes, n, codec) >= 0;
}
unsigned char *hf_get_at(Hf *h, long node, const HfCodec *codec, long *n)
{
	Rec r; u8 *blob, *out;
	*n = 0;
	if (node <= 0 || !rec_read(h, node, &r) || r.flag != FLAG_LIVE) { return NULL; }
	if (r.size == 0) { return (u8 *)calloc(1, 1); }               // (an empty file: nothing stored, nothing to decode)
	blob = blob_read(h, &r);
	if (!blob) { return NULL; }
	out = codec_decode(codec, blob + r.meta, (long)r.size, n);
	free(blob);
	return out;
}
unsigned char *hf_get(Hf *h, const char *path, const HfCodec *codec, long *n) { return hf_get_at(h, hf_find(h, path, codec), codec, n); }
int hf_delete(Hf *h, const char *path, const HfCodec *codec)
{
	static char parts[16][HF_NAME_MAX]; int np = split_path(path, parts), i; long parent = 0, node;
	if (np < 1) { return 0; }
	for (i = 0; parent >= 0 && i < np - 1; i++) { parent = find_child(h, parent, parts[i], codec); }
	if (parent < 0) { return 0; }
	{ char nm[HF_NAME_MAX]; strcpy(nm, parts[np - 1]); node = find_child(h, parent, nm, codec); }
	return node > 0 ? hf_delete_at(h, parent, node) : 0;
}

// --- create / open / close
static Hf *hf_new(const char *base, HfRom *img, long growth)
{
	Hf *h;
	if (!img || !base || strlen(base) > 1000) { return NULL; }
	h = (Hf *)calloc(1, sizeof(Hf));
	if (!h) { return NULL; }
	sprintf(h->pd, "%s.hfd", base); sprintf(h->pi, "%s.hfi", base); sprintf(h->pm, "%s.hfm", base);
	h->img = img; h->growth = growth; h->unit = HF_UNIT_DEFAULT;
	rng_begin();
	return h;
}
static void hf_free(Hf *h)
{
	if (h->d) { fclose(h->d); } if (h->i) { fclose(h->i); } if (h->m) { fclose(h->m); }
	free(h->ix); free(h->fr); free(h->frec); free(h);
}
Hf *hf_create(const char *base, long size, long growth, HfRom *image, long unit)
{
	Hf *h = hf_new(base, image, growth); HfEntry root; u8 plain[64], *meta; long pn, mn = 0, dsize, units; Rec r; int k;
	if (!h) { return NULL; }
	h->d = fopen(h->pd, "w+b"); h->i = fopen(h->pi, "w+b"); h->m = fopen(h->pm, "w+b");
	if (!h->d || !h->i || !h->m) { hf_free(h); return NULL; }
	for (k = 0; k < 16; k++) { h->guid[k] = (u8)rng_rb(); }
	h->unit = normalise_unit(unit > 0 ? unit : HF_UNIT_DEFAULT);
	h->written = now_s();
	memset(&root, 0, sizeof root); root.folder = 1; root.created = now_s(); root.modified = root.created;
	pn = meta_make(&root, plain);
	meta = u_encode(image, plain, pn, &mn);
	if (!meta) { hf_free(h); return NULL; }
	dsize = size > PREFIX_MAX + SUFFIX_MAX + mn + 1 ? size : PREFIX_MAX + SUFFIX_MAX + mn + 1;
	if (!fill_noise(h, 0, 0, dsize) || !fill_noise(h, 1, 0, index_size_for(dsize) + PREFIX_MAX + SUFFIX_MAX)) { free(meta); hf_free(h); return NULL; }
	h->dpre = PREFIX_MIN + rng_pick(PREFIX_MAX - PREFIX_MIN + 1); h->dsuf = SUFFIX_MIN + rng_pick(SUFFIX_MAX - SUFFIX_MIN + 1);
	h->ipre = PREFIX_MIN + rng_pick(PREFIX_MAX - PREFIX_MIN + 1); h->isuf = SUFFIX_MIN + rng_pick(SUFFIX_MAX - SUFFIX_MIN + 1);
	memset(&r, 0, sizeof r);
	r.flag = FLAG_LIVE; r.data = (u32)h->dpre; r.meta = (u32)mn; r.blob = hash_bytes(meta, mn);
	if (!envelope_write(h, 0, h->dpre, h->dsuf) || !envelope_write(h, 1, h->ipre, h->isuf) || !data_write(h, h->dpre, meta, mn) || !rec_write(h, 0, &r)) { free(meta); hf_free(h); return NULL; }
	free(meta);
	h->nrec = 1;
	units = round_up(h, mn);
	free_add(h, h->dpre + units, h->dlen - h->dsuf - h->dpre - units);
	flush_all(h);
	return h;
}
Hf *hf_open(const char *base, long growth, HfRom *image, int readonly)
{
	Hf *h = hf_new(base, image, growth); u8 g2[16]; long p = 0, s = 0, unit = 0, mlen; Rec r; HfEntry root; int ok;
	if (!h) { return NULL; }
	h->ro = readonly;
	h->d = fopen(h->pd, readonly ? "rb" : "r+b"); h->i = fopen(h->pi, readonly ? "rb" : "r+b");
	if (!h->d || !h->i) { hf_free(h); return NULL; }
	h->dlen = file_len(h->d); h->ilen = file_len(h->i);
	h->ix = (u8 *)malloc((size_t)(h->ilen > 0 ? h->ilen : 1));
	if (!h->ix || fseek(h->i, 0, SEEK_SET) != 0 || (long)fread(h->ix, 1, (size_t)h->ilen, h->i) != h->ilen) { hf_free(h); return NULL; }
	h->m = fopen(h->pm, readonly ? "rb" : "r+b");
	mlen = h->m ? file_len(h->m) : -1;
	if (!readonly && mlen != h->ilen)                             // the mirror is behind (or gone): the index's bytes again, whole
	{
		if (h->m) { fclose(h->m); }
		h->m = fopen(h->pm, "w+b");
		if (h->m) { fwrite(h->ix, 1, (size_t)h->ilen, h->m); fflush(h->m); }
	}
	ok = envelope_read(h, h->d, h->dlen, h->guid, &h->dpre, &h->dsuf, &unit);
	if (ok) { h->unit = normalise_unit(unit); h->written = h->written_read; }
	ok = ok && ((envelope_read(h, h->i, h->ilen, g2, &p, &s, NULL) && memcmp(g2, h->guid, 16) == 0)
		|| (h->m && envelope_read(h, h->m, file_len(h->m), g2, &p, &s, NULL) && memcmp(g2, h->guid, 16) == 0));
	if (ok) { h->ipre = p; h->isuf = s; }
	ok = ok && rec_read(h, 0, &r) && meta_of(h, 0, &r, NULL, &root) && root.folder && root.name[0] == 0;
	if (!ok || !rebuild_free(h)) { hf_free(h); return NULL; }
	return h;
}
// every file of the set gets a random time within the past five years, each its own
static void randomise_times(Hf *h)
{
	const char *p[3]; int k;
	p[0] = h->pd; p[1] = h->pi; p[2] = h->pm;
	for (k = 0; k < 3; k++) { port_file_time(p[k], now_s() - 1 - rng_pick(5L * 365 * 24 * 3600)); }
}
void hf_close(Hf *h)
{
	int ro;
	if (!h) { return; }
	ro = h->ro;
	if (!ro && h->written > 0) { envelope_stamp(h); flush_all(h); }
	if (h->d) { fclose(h->d); h->d = NULL; } if (h->i) { fclose(h->i); h->i = NULL; } if (h->m) { fclose(h->m); h->m = NULL; }
	if (!ro) { randomise_times(h); }
	hf_free(h);
}

// --- verify: the structure, and with files every live blob
static void mark_reachable(Hf *h, long node, u8 *seen, long count)
{
	Rec r, c; long child;
	if (node < 0 || node >= count || seen[node] || !rec_read(h, node, &r)) { return; }
	seen[node] = 1;
	child = (long)r.child;
	while (child > 0 && child < count && !seen[child])
	{
		mark_reachable(h, child, seen, count);
		child = rec_read(h, child, &c) ? (long)c.next : 0;
	}
}
int hf_verify(Hf *h, int files, HfReport *rep)
{
	long n, count = h->nrec; u8 b[HF_RECORD_SIZE], g[16], *seen; long p, s; Rec r;
	memset(rep, 0, sizeof *rep);
	rep->records = count;
	for (n = 0; n < count; n++)
	{
		long at = h->ipre + n * HF_RECORD_SIZE;
		if (fseek(h->i, at, SEEK_SET) != 0 || fread(b, 1, HF_RECORD_SIZE, h->i) != HF_RECORD_SIZE || !rec_decode(h, b, &r)) { rep->bad_index++; }
		if (h->m && (fseek(h->m, at, SEEK_SET) != 0 || fread(b, 1, HF_RECORD_SIZE, h->m) != HF_RECORD_SIZE || !rec_decode(h, b, &r))) { rep->bad_mirror++; }
		if (rec_read(h, n, &r) && r.flag != FLAG_DEAD)
		{
			rep->live++;
			if (r.chain != chain_hash(h, (long)r.child)) { rep->bad_chains++; }
			if (r.flag == FLAG_MARKEDOUT) { rep->marked_out++; }
			else if (files) { u8 *blob = blob_read(h, &r); if (!blob) { rep->bad_blobs++; } free(blob); }
		}
	}
	if (!envelope_read(h, h->d, h->dlen, g, &p, &s, NULL) || memcmp(g, h->guid, 16) != 0) { rep->bad_envelopes++; }
	if (!envelope_read(h, h->i, h->ilen, g, &p, &s, NULL) || memcmp(g, h->guid, 16) != 0) { rep->bad_envelopes++; }
	if (h->m && (!envelope_read(h, h->m, file_len(h->m), g, &p, &s, NULL) || memcmp(g, h->guid, 16) != 0)) { rep->bad_envelopes++; }
	seen = (u8 *)calloc((size_t)(count > 0 ? count : 1), 1);
	if (seen)
	{
		mark_reachable(h, 0, seen, count);
		for (n = 1; n < count; n++) { if (!seen[n] && rec_read(h, n, &r) && r.flag != FLAG_DEAD) { rep->orphans++; } }
		free(seen);
	}
	return !rep->bad_index && !rep->bad_mirror && !rep->bad_chains && !rep->bad_blobs && !rep->orphans && !rep->bad_envelopes;
}
