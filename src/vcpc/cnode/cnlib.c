// cnlib.c - see cnlib.h. The vCPC as a Cyborg Node environment runs in ring 2 with nothing under
// it but the hypervisor's calls (int 0x80: src/shared.h's SYS_ numbers) and M's gate. This is its C
// library:
//   - memory: one heap, from the end of the program's variables to the stack at the top of its RAM
//   - files and folders: a tree in its own RAM. CyborgOS's files are in the read-only image the
//     hypervisor maps at ENV_SYS (tools/mksys.js makes it): they are used where they are, never
//     copied. A file that is written is kept on the heap, so a vCPC's own files live as long as the
//     vCPC does, and a full copy of the vCPC (SYS_CLONE) has them too.
//   - the console: what is written to stdout and stderr goes to the hypervisor's serial console;
//     the screen and the keys are cn_screen and cn_tty_read
//   - the clock: microseconds since boot from the hypervisor, and the PC's clock as it was at boot
//   - sockets: none (N is not built) - every call fails cleanly
// © 2026 Cyborg Unicorn Pty Ltd - MIT License
#include "cnlib.h"
#include "../../shared.h"

int main(int argc, char **argv);
extern char g_dataLoad[], g_dataStart[], g_dataEnd[], g_bssEnd[];

#define BOOT ((BootBlock *)ENV_PRIV)

int errno = 0;

static inline unsigned long sys(unsigned long n, unsigned long a, unsigned long b, unsigned long c)
{
	unsigned long r;
	__asm__ __volatile__("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c) : "memory");
	return r;
}

// ---------------------------------------------------------------- memory: blocks in address order,
// each with a header (its size with the header, and whether it is free); first fit from a rover,
// a block that is too big is split, and free blocks that follow each other are joined when met
typedef struct { unsigned long size; unsigned long used; } Blk;
static char *heap_lo = 0, *heap_hi = 0, *heap_rover = 0;
static void heap_init(void)
{
	unsigned long lo = ((unsigned long)g_bssEnd + 4095UL) & ~4095UL;
	unsigned long hi = ENV_PRIV + BOOT->intPrivateBytes - VCPC_STACK;
	Blk *b = (Blk *)lo;
	heap_lo = (char *)lo; heap_hi = (char *)hi; heap_rover = heap_lo;
	b->size = hi - lo; b->used = 0;
}
static Blk *heap_join(Blk *b)
{
	while (!b->used && (char *)b + b->size < heap_hi && !((Blk *)((char *)b + b->size))->used)
	{
		Blk *n = (Blk *)((char *)b + b->size);
		if ((char *)n == heap_rover) { heap_rover = (char *)b; }
		b->size += n->size;
	}
	return b;
}
void *malloc(size_t n)
{
	unsigned long need = (((unsigned long)n + 15UL) & ~15UL) + sizeof(Blk);
	char *p = heap_rover; int wrapped = 0;
	if (need < n) { return 0; }
	for (;;)
	{
		Blk *b;
		if (p >= heap_hi) { if (wrapped) { return 0; } wrapped = 1; p = heap_lo; }
		b = (Blk *)p;
		if (!b->used)
		{
			heap_join(b);
			if (b->size >= need)
			{
				if (b->size >= need + sizeof(Blk) + 16) { Blk *r = (Blk *)(p + need); r->size = b->size - need; r->used = 0; b->size = need; }
				b->used = 1;
				heap_rover = p + b->size;
				return (void *)(b + 1);
			}
		}
		p += b->size;
	}
}
void free(void *p)
{
	Blk *b;
	if (!p) { return; }
	b = (Blk *)p - 1;
	b->used = 0;
	heap_join(b);
}
void *calloc(size_t n, size_t size) { size_t t = n * size; void *p = malloc(t); if (p) { memset(p, 0, t); } return p; }
void *realloc(void *p, size_t n)
{
	void *q; size_t old;
	if (!p) { return malloc(n); }
	old = (size_t)(((Blk *)p - 1)->size - sizeof(Blk));
	if (n <= old) { return p; }
	q = malloc(n);
	if (!q) { return 0; }
	memcpy(q, p, old);
	free(p);
	return q;
}
long cn_heap_free(void)
{
	long t = 0; char *p = heap_lo;
	while (p < heap_hi) { Blk *b = (Blk *)p; if (!b->used) { t += (long)b->size; } p += b->size; }
	return t;
}

// ---------------------------------------------------------------- string, ctype
void *memcpy(void *d, const void *s, size_t n)
{
	unsigned char *a = (unsigned char *)d; const unsigned char *b = (const unsigned char *)s;
	if ((((unsigned long)a | (unsigned long)b) & 1) == 0)
	{
		unsigned long *la = (unsigned long *)a; const unsigned long *lb = (const unsigned long *)b;
		while (n >= 4) { *la++ = *lb++; n -= 4; }
		a = (unsigned char *)la; b = (const unsigned char *)lb;
	}
	while (n > 0) { *a++ = *b++; n--; }
	return d;
}
void *memmove(void *d, const void *s, size_t n)
{
	unsigned char *a = (unsigned char *)d; const unsigned char *b = (const unsigned char *)s;
	if (a <= b || a >= b + n) { return memcpy(d, s, n); }
	a += n; b += n;
	while (n > 0) { *--a = *--b; n--; }
	return d;
}
void *memset(void *d, int c, size_t n)
{
	unsigned char *a = (unsigned char *)d; unsigned long v = (unsigned char)c;
	if (((unsigned long)a & 1) && n > 0) { *a++ = (unsigned char)c; n--; }
	if (n >= 4)
	{
		unsigned long *la = (unsigned long *)a;
		v |= v << 8; v |= v << 16;
		while (n >= 4) { *la++ = v; n -= 4; }
		a = (unsigned char *)la;
	}
	while (n > 0) { *a++ = (unsigned char)c; n--; }
	return d;
}
int memcmp(const void *a, const void *b, size_t n)
{
	const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
	for (; n > 0; n--, x++, y++) { if (*x != *y) { return (int)*x - (int)*y; } }
	return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) { n++; } return n; }
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) { } return r; }
char *strncpy(char *d, const char *s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) { d[i] = s[i]; } for (; i < n; i++) { d[i] = 0; } return d; }
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (int)(unsigned char)*a - (int)(unsigned char)*b; }
int strncmp(const char *a, const char *b, size_t n) { for (; n > 0; n--, a++, b++) { if (*a != *b || !*a) { return (int)(unsigned char)*a - (int)(unsigned char)*b; } } return 0; }
int toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
int tolower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int isprint(int c) { return c >= 32 && c < 127; }
int strcasecmp(const char *a, const char *b)
{
	while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
	return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}
char *strchr(const char *s, int c) { for (; ; s++) { if (*s == (char)c) { return (char *)s; } if (!*s) { return 0; } } }
char *strrchr(const char *s, int c) { const char *r = 0; for (; ; s++) { if (*s == (char)c) { r = s; } if (!*s) { return (char *)r; } } }
char *strstr(const char *s, const char *f)
{
	size_t n = strlen(f);
	if (!n) { return (char *)s; }
	for (; *s; s++) { if (*s == *f && strncmp(s, f, n) == 0) { return (char *)s; } }
	return 0;
}
char *strtok(char *s, const char *sep)
{
	static char *at = 0; char *start;
	if (s) { at = s; }
	if (!at) { return 0; }
	while (*at && strchr(sep, *at)) { at++; }
	if (!*at) { at = 0; return 0; }
	start = at;
	while (*at && !strchr(sep, *at)) { at++; }
	if (*at) { *at++ = 0; } else { at = 0; }
	return start;
}
char *strerror(int e) { (void)e; return "error"; }

// ---------------------------------------------------------------- stdlib
long strtol(const char *s, char **end, int base)
{
	long v = 0; int neg = 0, d;
	while (isspace((unsigned char)*s)) { s++; }
	if (*s == '-') { neg = 1; s++; } else if (*s == '+') { s++; }
	if (base == 0) { base = 10; if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; } }
	for (; ; s++)
	{
		if (isdigit((unsigned char)*s)) { d = *s - '0'; } else if (isalpha((unsigned char)*s)) { d = toupper((unsigned char)*s) - 'A' + 10; } else { break; }
		if (d >= base) { break; }
		v = v * base + d;
	}
	if (end) { *end = (char *)s; }
	return neg ? -v : v;
}
long atol(const char *s) { return strtol(s, 0, 10); }
int atoi(const char *s) { return (int)strtol(s, 0, 10); }
int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
long long llabs(long long v) { return v < 0 ? -v : v; }
static unsigned long rand_state = 1;
void srand(unsigned seed) { rand_state = seed ? seed : 1; }
int rand(void) { rand_state = rand_state * 1103515245UL + 12345UL; return (int)((rand_state >> 1) & 0x7FFFFFFFUL); }
char *getenv(const char *name) { (void)name; return 0; }
// qsort: a heap sort (no recursion, no extra memory), elements swapped a byte at a time
static void qs_swap(char *a, char *b, size_t size) { while (size-- > 0) { char t = *a; *a++ = *b; *b++ = t; } }
static void qs_sift(char *base, size_t size, size_t root, size_t n, int (*cmp)(const void *, const void *))
{
	for (;;)
	{
		size_t child = root * 2 + 1;
		if (child >= n) { return; }
		if (child + 1 < n && cmp(base + child * size, base + (child + 1) * size) < 0) { child++; }
		if (cmp(base + root * size, base + child * size) >= 0) { return; }
		qs_swap(base + root * size, base + child * size, size);
		root = child;
	}
}
void qsort(void *b, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
	char *base = (char *)b; size_t i;
	if (n < 2) { return; }
	for (i = n / 2; i > 0; i--) { qs_sift(base, size, i - 1, n, cmp); }
	for (i = n - 1; i > 0; i--) { qs_swap(base, base + i * size, size); qs_sift(base, size, 0, i, cmp); }
}

// ---------------------------------------------------------------- stdio: the formatted part
extern unsigned long long __udivmoddi4(unsigned long long a, unsigned long long b, unsigned long long *rem);
// printf's part of the family: % [-] [0] [width | *] [.precision | .*] [l | ll | z] d i u x X c s %
typedef struct { char *s; size_t max, n; FILE *f; } Sink;
static void sink_put(Sink *k, char c)
{
	if (k->f) { fputc(c, k->f); }
	else if (k->n + 1 < k->max) { k->s[k->n] = c; }
	k->n++;
}
static int fmt_core(Sink *k, const char *fmt, va_list ap)
{
	for (; *fmt; fmt++)
	{
		int left = 0, zero = 0, width = 0, prec = -1, lng = 0, neg = 0, len = 0, pad, i; char tmp[24]; const char *str = 0; unsigned long long u = 0; int base = 0, upper = 0;
		if (*fmt != '%') { sink_put(k, *fmt); continue; }
		fmt++;
		for (; *fmt == '-' || *fmt == '0'; fmt++) { if (*fmt == '-') { left = 1; } else { zero = 1; } }
		if (*fmt == '*') { width = va_arg(ap, int); if (width < 0) { left = 1; width = -width; } fmt++; }
		else { while (isdigit((unsigned char)*fmt)) { width = width * 10 + (*fmt++ - '0'); } }
		if (*fmt == '.') { fmt++; prec = 0; if (*fmt == '*') { prec = va_arg(ap, int); fmt++; } else { while (isdigit((unsigned char)*fmt)) { prec = prec * 10 + (*fmt++ - '0'); } } }
		while (*fmt == 'l' || *fmt == 'z') { lng += (*fmt == 'l') ? 1 : 0; fmt++; }
		switch (*fmt)
		{
			case 'd': case 'i':
			{
				long long v = lng >= 2 ? va_arg(ap, long long) : (lng == 1 ? (long long)va_arg(ap, long) : (long long)va_arg(ap, int));
				if (v < 0) { neg = 1; u = (unsigned long long)(-v); } else { u = (unsigned long long)v; }
				base = 10; break;
			}
			case 'u': base = 10; u = lng >= 2 ? va_arg(ap, unsigned long long) : (lng == 1 ? (unsigned long long)va_arg(ap, unsigned long) : (unsigned long long)va_arg(ap, unsigned)); break;
			case 'X': upper = 1; /* and as x */
			case 'x': base = 16; u = lng >= 2 ? va_arg(ap, unsigned long long) : (lng == 1 ? (unsigned long long)va_arg(ap, unsigned long) : (unsigned long long)va_arg(ap, unsigned)); break;
			case 'c': tmp[0] = (char)va_arg(ap, int); str = tmp; len = 1; break;
			case 's': str = va_arg(ap, const char *); if (!str) { str = "(null)"; } len = (int)strlen(str); if (prec >= 0 && len > prec) { len = prec; } break;
			case '%': tmp[0] = '%'; str = tmp; len = 1; break;
			case 0: return (int)k->n;
			default: tmp[0] = *fmt; str = tmp; len = 1; break;
		}
		if (base)
		{
			char *e = tmp + sizeof tmp; char *p = e;
			if ((u >> 32) == 0)
			{
				unsigned long w = (unsigned long)u;
				do { unsigned long dg = w % (unsigned long)base; *--p = (char)(dg < 10 ? '0' + dg : (upper ? 'A' : 'a') + dg - 10); w /= (unsigned long)base; } while (w);
			}
			else
			{
				do { unsigned long long r; u = __udivmoddi4(u, (unsigned long long)base, &r); *--p = (char)(r < 10 ? '0' + (int)r : (upper ? 'A' : 'a') + (int)r - 10); } while (u);
			}
			len = (int)(e - p);
			pad = width - len - neg;
			if (!left && !zero) { for (i = 0; i < pad; i++) { sink_put(k, ' '); } }
			if (neg) { sink_put(k, '-'); }
			if (!left && zero) { for (i = 0; i < pad; i++) { sink_put(k, '0'); } }
			for (i = 0; i < len; i++) { sink_put(k, p[i]); }
			if (left) { for (i = 0; i < pad; i++) { sink_put(k, ' '); } }
		}
		else
		{
			pad = width - len;
			if (!left) { for (i = 0; i < pad; i++) { sink_put(k, ' '); } }
			for (i = 0; i < len; i++) { sink_put(k, str[i]); }
			if (left) { for (i = 0; i < pad; i++) { sink_put(k, ' '); } }
		}
	}
	return (int)k->n;
}
int vsnprintf(char *s, size_t n, const char *fmt, va_list ap)
{
	Sink k; int r;
	k.s = s; k.max = n; k.n = 0; k.f = 0;
	r = fmt_core(&k, fmt, ap);
	if (n > 0) { s[k.n < n ? k.n : n - 1] = 0; }
	return r;
}
int snprintf(char *s, size_t n, const char *fmt, ...) { va_list ap; int r; va_start(ap, fmt); r = vsnprintf(s, n, fmt, ap); va_end(ap); return r; }
int sprintf(char *s, const char *fmt, ...) { va_list ap; int r; va_start(ap, fmt); r = vsnprintf(s, 0x7FFFFFFF, fmt, ap); va_end(ap); return r; }
static int vfprintf_(FILE *f, const char *fmt, va_list ap) { Sink k; int r; k.s = 0; k.max = 0; k.n = 0; k.f = f; r = fmt_core(&k, fmt, ap); if (f == stderr) { fflush(f); } return r; }
int fprintf(FILE *f, const char *fmt, ...) { va_list ap; int r; va_start(ap, fmt); r = vfprintf_(f, fmt, ap); va_end(ap); return r; }
int printf(const char *fmt, ...) { va_list ap; int r; va_start(ap, fmt); r = vfprintf_(stdout, fmt, ap); va_end(ap); return r; }
// sscanf: %d with a width (%4d), and literal characters - what the build number's reading needs
int sscanf(const char *s, const char *fmt, ...)
{
	va_list ap; int got = 0;
	va_start(ap, fmt);
	for (; *fmt; fmt++)
	{
		if (*fmt == '%')
		{
			int width = 0, n = 0, v = 0, neg = 0; int *out;
			fmt++;
			while (isdigit((unsigned char)*fmt)) { width = width * 10 + (*fmt++ - '0'); }
			if (*fmt != 'd') { break; }
			if (*s == '-' && (!width || width > 1)) { neg = 1; s++; n++; }
			if (!isdigit((unsigned char)*s)) { break; }
			while (isdigit((unsigned char)*s) && (!width || n < width)) { v = v * 10 + (*s++ - '0'); n++; }
			out = va_arg(ap, int *); *out = neg ? -v : v; got++;
		}
		else if (*fmt == *s) { s++; }
		else { break; }
	}
	va_end(ap);
	return got;
}

// ---------------------------------------------------------------- the clock
static unsigned long long clock_us(void) { unsigned long long us = 0; sys(SYS_TIME, (unsigned long)&us, 0, 0); return us; }
long long cn_clock_ms(void) { return (long long)__udivmoddi4(clock_us(), 1000ULL, 0); }
time_t time(time_t *t)
{
	long v = (long)BOOT->intBootSeconds + (long)__udivmoddi4(clock_us(), 1000000ULL, 0);
	if (t) { *t = v; }
	return v;
}
long clock(void) { return (long)cn_clock_ms(); }
void cn_yield(void) { sys(SYS_YIELD, 0, 0, 0); }
void cn_sleep_ms(int ms) { if (ms > 0) { sys(SYS_SLEEP, (unsigned long)ms, 0, 0); } else { cn_yield(); } }
unsigned long cn_entropy(void)
{
	static unsigned long turn = 0; unsigned long long us = clock_us();
	turn = turn * 69069UL + 1UL;
	return (unsigned long)us ^ (unsigned long)(us >> 32) ^ turn ^ ((unsigned long)BOOT->strId[0] << 24);
}
struct tm *localtime(const time_t *t)
{
	static struct tm tm; static const int md[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	long v = *t, days = v / 86400L, rem = v % 86400L; int y = 1970, m = 0;
	if (rem < 0) { rem += 86400L; days--; }
	tm.tm_hour = (int)(rem / 3600L); tm.tm_min = (int)((rem % 3600L) / 60L); tm.tm_sec = (int)(rem % 60L);
	tm.tm_wday = (int)((days + 4) % 7);
	for (;;) { int yd = ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 366 : 365; if (days < yd) { break; } days -= yd; y++; }
	tm.tm_yday = (int)days;
	for (m = 0; m < 12; m++) { int d = md[m] + ((m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) ? 1 : 0); if (days < d) { break; } days -= d; }
	tm.tm_year = y - 1900; tm.tm_mon = m; tm.tm_mday = (int)days + 1; tm.tm_isdst = 0;
	return &tm;
}

// ---------------------------------------------------------------- files and folders: a tree of
// nodes. A node from the image has its content where the image is (ro: not to be written there); a
// file that is written has its content on the heap (an image file is copied there first).
// The image (tools/mksys.js): "CNODEFS1", the count, the image's length, then the count entries of
// 128 bytes - where the content is, its length, its time, 1 for a folder, the path (111 characters
// at most, / between its parts) - and then the contents
typedef struct RNode
{
	char name[64];
	int dir, ro, gone;                      // gone: deleted while it was open - out of the tree, freed when its last handle closes
	long size, cap, mtime;
	unsigned char *data;
	struct RNode *parent, *child, *next;
} RNode;
static RNode fs_root;

static RNode *node_child(RNode *d, const char *name, int len)
{
	RNode *c;
	for (c = d->child; c; c = c->next) { if ((int)strlen(c->name) == len && memcmp(c->name, name, (size_t)len) == 0) { return c; } }
	return 0;
}
static RNode *node_add(RNode *d, const char *name, int len, int dir)
{
	RNode *c, *last;
	if (len < 1 || len > 63) { return 0; }
	c = (RNode *)calloc(1, sizeof(RNode));
	if (!c) { return 0; }
	memcpy(c->name, name, (size_t)len); c->dir = dir; c->parent = d; c->mtime = (long)time(0);
	if (!d->child) { d->child = c; } else { for (last = d->child; last->next; last = last->next) { } last->next = c; }
	return c;
}
// a path's node; with parent, the folder it is (or would be) in and where its last part starts
static RNode *node_find(const char *path, RNode **parent, const char **last, int *lastlen)
{
	RNode *d = &fs_root, *c = &fs_root; const char *p = path;
	if (parent) { *parent = 0; }
	for (;;)
	{
		const char *s; int n;
		while (*p == '/') { p++; }
		if (!*p) { return c; }
		for (s = p; *p && *p != '/'; p++) { }
		n = (int)(p - s);
		if (!c || !c->dir) { return 0; }
		d = c;
		if (n == 1 && s[0] == '.') { continue; }
		if (n == 2 && s[0] == '.' && s[1] == '.') { c = d->parent ? d->parent : d; continue; }
		c = node_child(d, s, n);
		{ const char *q = p; while (*q == '/') { q++; } if (!*q) { if (parent) { *parent = d; } if (last) { *last = s; } if (lastlen) { *lastlen = n; } return c; } }
		if (!c) { return 0; }
	}
}
static void node_unlink(RNode *c)
{
	RNode *d = c->parent, *x;
	if (!d) { return; }
	if (d->child == c) { d->child = c->next; }
	else { for (x = d->child; x && x->next != c; x = x->next) { } if (x) { x->next = c->next; } }
	c->parent = 0; c->next = 0;
}
static void fs_init(void)
{
	const unsigned char *img = (const unsigned char *)ENV_SYS; unsigned long n, i, total;
	memset(&fs_root, 0, sizeof fs_root); fs_root.dir = 1;
	if (BOOT->intSysBytes < 16 || memcmp(img, "CNODEFS1", 8) != 0) { return; }
	n = *(const unsigned long *)(img + 8); total = *(const unsigned long *)(img + 12);
	if (total > BOOT->intSysBytes || 16 + n * 128 > total) { return; }
	for (i = 0; i < n; i++)
	{
		const unsigned char *e = img + 16 + i * 128; const unsigned long *w = (const unsigned long *)e;
		const char *path = (const char *)(e + 16); RNode *parent = 0, *c; const char *last = 0; int lastlen = 0;
		if (w[0] > total || w[1] > total - w[0]) { continue; }
		c = node_find(path, &parent, &last, &lastlen);
		if (c || !parent) { continue; }
		c = node_add(parent, last, lastlen, (int)(w[3] & 1));
		if (!c) { break; }
		c->mtime = (long)w[2];
		if (!c->dir) { c->data = (unsigned char *)(img + w[0]); c->size = (long)w[1]; c->cap = 0; c->ro = 1; }
	}
}
// room for n bytes of content, on the heap (an image file's content is copied there first)
static int node_room(RNode *c, long n)
{
	unsigned char *q; long cap;
	if (!c->ro && n <= c->cap) { return 1; }
	cap = c->ro ? c->size : c->cap;
	if (cap < 256) { cap = 256; }
	while (cap < n) { cap += cap < 1048576L ? cap : 1048576L; }
	q = (unsigned char *)malloc((size_t)cap);
	if (!q) { return 0; }
	if (c->size > 0) { memcpy(q, c->data, (size_t)c->size); }
	if (!c->ro) { free(c->data); }
	c->data = q; c->cap = cap; c->ro = 0;
	return 1;
}

struct CnFile { int used, con, err, eof, write; RNode *n; long pos; char *out; int nout; };
#define NFILES 80
#define OUTBUF 2048
static struct CnFile files[NFILES];
static char outbufs[2][OUTBUF];
FILE *stdin = &files[0], *stdout = &files[1], *stderr = &files[2];

static void raw_out(const char *s, long n) { while (n > 0) { long k = n > 2048 ? 2048 : n; sys(SYS_CON_WRITE, (unsigned long)s, (unsigned long)k, 0); s += k; n -= k; } }   // (the hypervisor takes 4096 at most in one call)
int fflush(FILE *f)
{
	if (!f) { fflush(stdout); fflush(stderr); return 0; }
	if (f->out && f->nout > 0) { raw_out(f->out, f->nout); f->nout = 0; }
	return 0;
}
FILE *fopen(const char *path, const char *mode)
{
	int i, plus = strchr(mode, '+') != 0; RNode *c, *parent = 0; const char *last = 0; int lastlen = 0;
	for (i = 3; i < NFILES && files[i].used; i++) { }
	if (i >= NFILES) { return 0; }
	c = node_find(path, &parent, &last, &lastlen);
	if (c && c->dir) { errno = ENOENT; return 0; }
	if (mode[0] == 'r') { if (!c) { errno = ENOENT; return 0; } }
	else
	{
		if (!c) { if (!parent) { errno = ENOENT; return 0; } c = node_add(parent, last, lastlen, 0); if (!c) { errno = ENOENT; return 0; } }
		else if (mode[0] == 'w') { if (!c->ro) { free(c->data); } c->data = 0; c->size = 0; c->cap = 0; c->ro = 0; c->mtime = (long)time(0); }
	}
	memset(&files[i], 0, sizeof files[i]);
	files[i].used = 1; files[i].n = c; files[i].write = (mode[0] != 'r') || plus;
	if (mode[0] == 'a') { files[i].pos = c->size; }
	return &files[i];
}
static int node_open(RNode *c);
static void node_free(RNode *c);
int fclose(FILE *f)
{
	RNode *c;
	if (!f || !f->used) { return EOF; }
	fflush(f);
	if (!f->con) { c = f->n; f->used = 0; f->n = 0; if (c && c->gone && !node_open(c)) { node_free(c); } }
	return 0;
}
size_t fread(void *buf, size_t size, size_t n, FILE *f)
{
	long want = (long)(size * n), have;
	if (!f || !f->used || f->con || !f->n || want < 1) { return 0; }
	have = f->n->size - f->pos;
	if (have <= 0) { f->eof = 1; return 0; }
	if (want > have) { want = have; f->eof = 1; }
	memcpy(buf, f->n->data + f->pos, (size_t)want);
	f->pos += want;
	return (size_t)(want / (long)size);
}
size_t fwrite(const void *buf, size_t size, size_t n, FILE *f)
{
	long want = (long)(size * n);
	if (!f || !f->used || want < 1) { return 0; }
	if (f->con)
	{
		if (!f->out) { return n; }
		if (f->nout + want > OUTBUF) { fflush(f); }
		if (want > OUTBUF) { raw_out((const char *)buf, want); }
		else { memcpy(f->out + f->nout, buf, (size_t)want); f->nout += (int)want; }
		return n;
	}
	if (!f->write || !f->n) { f->err = 1; return 0; }
	if (!node_room(f->n, f->pos + want)) { f->err = 1; return 0; }
	if (f->pos > f->n->size) { memset(f->n->data + f->n->size, 0, (size_t)(f->pos - f->n->size)); }
	memcpy(f->n->data + f->pos, buf, (size_t)want);
	f->pos += want;
	if (f->pos > f->n->size) { f->n->size = f->pos; }
	f->n->mtime = (long)time(0);
	return n;
}
int fseek(FILE *f, long at, int whence)
{
	long to;
	if (!f || !f->used || f->con || !f->n) { return -1; }
	to = whence == SEEK_SET ? at : (whence == SEEK_CUR ? f->pos + at : f->n->size + at);
	if (to < 0) { return -1; }
	f->pos = to; f->eof = 0;
	return 0;
}
long ftell(FILE *f) { if (!f || !f->used || f->con) { return -1; } return f->pos; }
char *fgets(char *s, int n, FILE *f)
{
	int k = 0; char c;
	while (k < n - 1 && fread(&c, 1, 1, f) == 1) { s[k++] = c; if (c == '\n') { break; } }
	s[k] = 0;
	return k > 0 ? s : 0;
}
int fputc(int c, FILE *f) { char b = (char)c; fwrite(&b, 1, 1, f); if (c == '\n' && f == stderr) { fflush(f); } return c; }
int putchar(int c) { return fputc(c, stdout); }
int fputs(const char *s, FILE *f) { fwrite(s, 1, strlen(s), f); return 0; }
int puts(const char *s) { fputs(s, stdout); fputc('\n', stdout); return 0; }
static int node_open(RNode *c) { int i; for (i = 3; i < NFILES; i++) { if (files[i].used && files[i].n == c) { return 1; } } return 0; }
static void node_free(RNode *c) { if (!c->ro) { free(c->data); } free(c); }
int remove(const char *path)
{
	RNode *c = node_find(path, 0, 0, 0);
	if (!c || c == &fs_root || (c->dir && c->child)) { errno = ENOENT; return -1; }
	node_unlink(c);
	if (node_open(c)) { c->gone = 1; } else { node_free(c); }           // (open: as on Unix, gone from the folder now, its handles good until they close)
	return 0;
}
int unlink(const char *path) { RNode *c = node_find(path, 0, 0, 0); if (!c || c->dir) { errno = ENOENT; return -1; } return remove(path); }
int rmdir(const char *path) { RNode *c = node_find(path, 0, 0, 0); if (!c || !c->dir) { errno = ENOENT; return -1; } return remove(path); }
int rename(const char *from, const char *to)
{
	RNode *c = node_find(from, 0, 0, 0), *parent = 0, *t, *last2; const char *last = 0; int lastlen = 0;
	if (!c || c == &fs_root) { errno = ENOENT; return -1; }
	t = node_find(to, &parent, &last, &lastlen);
	if (t == c) { return 0; }
	if (!parent || lastlen < 1 || lastlen > 63) { errno = ENOENT; return -1; }
	if (t) { if (t->dir || node_open(t)) { errno = ENOENT; return -1; } node_unlink(t); node_free(t); }
	node_unlink(c);
	memset(c->name, 0, sizeof c->name); memcpy(c->name, last, (size_t)lastlen);
	c->parent = parent;
	if (!parent->child) { parent->child = c; } else { for (last2 = parent->child; last2->next; last2 = last2->next) { } last2->next = c; }
	return 0;
}
int mkdir(const char *path, int mode)
{
	RNode *parent = 0, *c; const char *last = 0; int lastlen = 0;
	(void)mode;
	c = node_find(path, &parent, &last, &lastlen);
	if (c || !parent) { errno = ENOENT; return -1; }
	return node_add(parent, last, lastlen, 1) ? 0 : -1;
}
int stat(const char *path, struct stat *sb)
{
	RNode *c = node_find(path, 0, 0, 0);
	if (!c) { errno = ENOENT; return -1; }
	sb->st_mode = c->dir ? S_IFDIR : S_IFREG; sb->st_size = c->dir ? 0 : c->size; sb->st_mtime = (time_t)c->mtime;
	return 0;
}
struct CnDir { RNode *at; struct dirent de; };
DIR *opendir(const char *path)
{
	RNode *c = node_find(path, 0, 0, 0); DIR *d;
	if (!c || !c->dir) { errno = ENOENT; return 0; }
	d = (DIR *)calloc(1, sizeof(DIR));
	if (!d) { return 0; }
	d->at = c->child;
	return d;
}
struct dirent *readdir(DIR *d)
{
	if (!d->at) { return 0; }
	snprintf(d->de.d_name, sizeof d->de.d_name, "%s", d->at->name);
	d->at = d->at->next;
	return &d->de;
}
int closedir(DIR *d) { free(d); return 0; }

// ---------------------------------------------------------------- the console and the other vCPCs
int cn_tty_read(unsigned char *b, int max) { return (int)sys(SYS_CON_READ, (unsigned long)b, (unsigned long)max, 0); }
int cn_screen(const unsigned char *cells, int cols, int rows, int x, int y)
{
	return (int)sys(SYS_SCREEN, (unsigned long)cells, (unsigned long)(cols | (rows << 8)), (unsigned long)(x | (y << 8)));
}
int cn_con_state(void) { return (int)sys(SYS_CON_STATE, 0, 0, 0); }
void cn_con_next(void) { sys(SYS_CON_NEXT, 0, 0, 0); }
int cn_clone(char *id64) { unsigned long r = sys(SYS_CLONE, (unsigned long)id64, 0, 0); return r == SYS_ERROR ? -1 : (int)r; }
int cn_like(char *id64, const char *args)
{
	static char line[ARGS_MAX]; unsigned long r;
	if (args) { snprintf(line, sizeof line, "%s", args); }
	r = sys(SYS_LIKE, (unsigned long)id64, args ? (unsigned long)line : 0, 0);
	return r == SYS_ERROR ? -1 : (int)r;
}

// ---------------------------------------------------------------- the node: a NODE command's line
// turned into the hypervisor's asks (SYS_NODE) and the answer into text. The hypervisor serves the
// control vCPC only; in any other vCPC every ask comes back refused and the answer says so
static NodeAsk node_ask;
static const char *node_word(const char *p, char *w, int max)
{
	int n = 0;
	while (*p == ' ') { p++; }
	while (*p && *p != ' ') { if (n < max - 1) { w[n++] = *p; } p++; }
	w[n] = 0;
	while (*p == ' ') { p++; }
	return p;
}
static const char *node_why(unsigned long r, const char *id)
{
	static char why[112];
	if (r == NODE_NONE) { snprintf(why, sizeof why, "NODE: there is no environment %s", id); }
	else if (r == NODE_FULL) { snprintf(why, sizeof why, "NODE: no room for another"); }
	else if (r == NODE_NO) { snprintf(why, sizeof why, "NODE: not for the control vCPC"); }
	else if (r == NODE_DEEP) { snprintf(why, sizeof why, "NODE: %s can have no more (its id would be too long, or it has had 65535)", id); }
	else { snprintf(why, sizeof why, "NODE: refused - this is vCPC %s, and only the control vCPC (0) may ask", BOOT->strId); }
	return why;
}
void cn_node(const char *line, char *out, int max)
{
	char verb[12], id[ENV_ID_BYTES], more[8]; const char *rest; unsigned long r; int o = 0, i;
	rest = node_word(line, verb, sizeof verb);
	for (i = 0; verb[i]; i++) { verb[i] = (char)tolower((unsigned char)verb[i]); }
	memset(&node_ask, 0, sizeof node_ask);
	out[0] = 0;
	if (!verb[0] || !strcmp(verb, "list"))
	{
		for (i = 0; ; i++)
		{
			node_ask.intIndex = (unsigned long)i;
			r = sys(SYS_NODE, NODE_LIST, (unsigned long)&node_ask, 0);
			if (r == NODE_END) { break; }
			if (r == NODE_NONE) { continue; }
			if (r != NODE_OK) { snprintf(out, (size_t)max, "%s\n", node_why(r, "")); return; }
			if (o == 0) { o += snprintf(out + o, (size_t)(max - o), "id                       kind     network  console\n"); }
			if (o < max - 80)
			{
				o += snprintf(out + o, (size_t)(max - o), "%-24s %-8s %-8s %s\n", node_ask.strNew,
					node_ask.intKind == KIND_CONTROL ? "control" : (node_ask.intKind == KIND_NETWORK ? "network" : "client"),
					node_ask.intKind == KIND_CLIENT ? (node_ask.intNet ? "yes" : "no") : "-", node_ask.intConsole ? "here" : "");
			}
		}
		return;
	}
	if (!strcmp(verb, "new"))
	{
		snprintf(node_ask.strArgs, sizeof node_ask.strArgs, "%s", rest);
		r = sys(SYS_NODE, NODE_NEW, (unsigned long)&node_ask, 0);
		if (r == NODE_OK) { snprintf(out, (size_t)max, "vCPC %s started\n", node_ask.strNew); } else { snprintf(out, (size_t)max, "%s\n", node_why(r, "")); }
		return;
	}
	rest = node_word(rest, id, sizeof id);
	for (i = 0; id[i]; i++) { id[i] = (char)toupper((unsigned char)id[i]); }
	snprintf(node_ask.strId, sizeof node_ask.strId, "%s", id);
	if (id[0] && !strcmp(verb, "dup"))
	{
		r = sys(SYS_NODE, NODE_DUP, (unsigned long)&node_ask, 0);
		if (r == NODE_OK) { snprintf(out, (size_t)max, "vCPC %s is a duplicate of %s\n", node_ask.strNew, id); } else { snprintf(out, (size_t)max, "%s\n", node_why(r, id)); }
	}
	else if (id[0] && !strcmp(verb, "like"))
	{
		r = sys(SYS_NODE, NODE_LIKE, (unsigned long)&node_ask, 0);
		if (r == NODE_OK) { snprintf(out, (size_t)max, "vCPC %s is a like version of %s\n", node_ask.strNew, id); } else { snprintf(out, (size_t)max, "%s\n", node_why(r, id)); }
	}
	else if (id[0] && !strcmp(verb, "kill"))
	{
		r = sys(SYS_NODE, NODE_KILL, (unsigned long)&node_ask, 0);
		if (r == NODE_OK) { snprintf(out, (size_t)max, "vCPC %s ended\n", id); } else { snprintf(out, (size_t)max, "%s\n", node_why(r, id)); }
	}
	else if (id[0] && !strcmp(verb, "go"))
	{
		r = sys(SYS_NODE, NODE_GO, (unsigned long)&node_ask, 0);
		if (r == NODE_OK) { snprintf(out, (size_t)max, "the console goes to vCPC %s (Esc twice comes back here)\n", id); } else { snprintf(out, (size_t)max, "%s\n", node_why(r, id)); }
	}
	else if (id[0] && !strcmp(verb, "net"))
	{
		node_word(rest, more, sizeof more);
		for (i = 0; more[i]; i++) { more[i] = (char)tolower((unsigned char)more[i]); }
		if (strcmp(more, "on") && strcmp(more, "off")) { snprintf(out, (size_t)max, "NODE NET id ON|OFF\n"); return; }
		node_ask.intOn = !strcmp(more, "on");
		r = sys(SYS_NODE, NODE_NET, (unsigned long)&node_ask, 0);
		if (r == NODE_OK) { snprintf(out, (size_t)max, node_ask.intOn ? "vCPC %s has the network\n" : "the network is taken from vCPC %s\n", id); } else { snprintf(out, (size_t)max, "%s\n", node_why(r, id)); }
	}
	else
	{
		snprintf(out, (size_t)max, "NODE [LIST] | NEW | DUP id | LIKE id | GO id | KILL id | NET id ON|OFF\n");
	}
}
const char *cn_id(void) { return BOOT->strId; }

// ---------------------------------------------------------------- N: through the hypervisor, for a
// vCPC that has been given the network. One connection: opened, the bytes sent, the answer waited
// for (asleep between looks, so N gets its turn), closed
int cn_net_ask(const void *bytes, int n, void *reply, int max, int wait_ms)
{
	unsigned long c = sys(SYS_NET_OPEN, 0, 0, 0), r = 0; long long end;
	if (c == SYS_ERROR) { return -1; }
	if (sys(SYS_NET_SEND, c, (unsigned long)bytes, (unsigned long)n) == SYS_ERROR) { return -1; }
	end = cn_clock_ms() + wait_ms;
	for (;;)
	{
		r = sys(SYS_NET_RECV, c, (unsigned long)reply, (unsigned long)max);
		if (r == SYS_ERROR) { return -1; }
		if (r > 0 || cn_clock_ms() >= end) { break; }
		cn_sleep_ms(5);
	}
	sys(SYS_NET_CLOSE, c, 0, 0);
	return (int)r;
}

unsigned long cn_net_open(void) { unsigned long c = sys(SYS_NET_OPEN, 0, 0, 0); return c == SYS_ERROR ? 0 : c; }
int cn_net_send(unsigned long c, const void *bytes, int n) { unsigned long r = sys(SYS_NET_SEND, c, (unsigned long)bytes, (unsigned long)n); return r == SYS_ERROR ? -1 : (int)r; }
int cn_n_calls_refused(void)
{
	static NEvent ev; static char room[64];
	return sys(SYS_N_TAKE, (unsigned long)&ev, (unsigned long)room, sizeof room) == SYS_ERROR
		&& sys(SYS_N_GIVE, 0x101, (unsigned long)room, 4) == SYS_ERROR && sys(SYS_N_PORT, 0, 0, 0) == SYS_ERROR;
}

// ---------------------------------------------------------------- M: asked through its gate (the
// CPU switches to ring 1), with a request block of this vCPC's own (src/shared.h's MRequest)
static unsigned long m_call(unsigned long op, MRequest *req)
{
	unsigned long r, b, c;
	__asm__ __volatile__("lcall $0x42, $0" : "=a"(r), "=c"(b), "=d"(c) : "a"(op), "b"((unsigned long)req) : "memory", "cc");
	return r;
}
int cn_keys(void)
{
	MRequest req; int n = 0; unsigned long h = 0;
	do { memset(&req, 0, sizeof req); req.intHandle = h; h = m_call(M_KEY_NEXT, &req); if (h != 0 && h != M_ERROR) { n++; } } while (h != 0 && h != M_ERROR && n < 100000);
	return n;
}
unsigned long cn_key_add(void)
{
	MRequest req; unsigned char *k = (unsigned char *)malloc(KEY_BYTES); unsigned long h, i;
	if (!k) { return 0; }
	for (i = 0; i < KEY_BYTES; i++) { k[i] = (unsigned char)(cn_entropy() >> 7); }
	memset(&req, 0, sizeof req); req.intAddress = (unsigned long)k;
	h = m_call(M_KEY_ADD, &req);
	memset(k, 0, KEY_BYTES); free(k);
	return h == M_ERROR ? 0 : h;
}

unsigned long cn_key_create(unsigned long bytes)   // <--- NEW: M makes a key of this size itself; the handle, or 0
{
	MRequest req; unsigned long h;
	memset(&req, 0, sizeof req); req.intLength = bytes;
	h = m_call(M_KEY_CREATE, &req);
	return h == M_ERROR ? 0 : h;
}

// ---------------------------------------------------------------- sockets: none yet
int socket(int domain, int type, int protocol) { (void)domain; (void)type; (void)protocol; return -1; }
int connect(int s, const struct sockaddr *a, socklen_t len) { (void)s; (void)a; (void)len; return -1; }
int bind(int s, const struct sockaddr *a, socklen_t len) { (void)s; (void)a; (void)len; return -1; }
int listen(int s, int backlog) { (void)s; (void)backlog; return -1; }
int accept(int s, struct sockaddr *a, socklen_t *len) { (void)s; (void)a; (void)len; return -1; }
long send(int s, const void *buf, size_t n, int flags) { (void)s; (void)buf; (void)n; (void)flags; return -1; }
long recv(int s, void *buf, size_t n, int flags) { (void)s; (void)buf; (void)n; (void)flags; return -1; }
int setsockopt(int s, int level, int name, const void *val, socklen_t len) { (void)s; (void)level; (void)name; (void)val; (void)len; return -1; }
int getsockopt(int s, int level, int name, void *val, socklen_t *len) { (void)s; (void)level; (void)name; (void)val; (void)len; return -1; }
int select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv) { (void)nfds; (void)r; (void)w; (void)e; (void)tv; return 0; }
int getaddrinfo(const char *host, const char *service, const struct addrinfo *hints, struct addrinfo **res) { (void)host; (void)service; (void)hints; (void)res; return -1; }
void freeaddrinfo(struct addrinfo *res) { (void)res; }

// ---------------------------------------------------------------- start and end
#define NATEXIT 8
static void (*exits[NATEXIT])(void); static int nexits = 0;
static int g_argc; static char *g_argv[40]; static char progname[8] = "vcpc"; static char argline[ARGS_MAX + 1];
int atexit(void (*fn)(void)) { if (nexits >= NATEXIT) { return -1; } exits[nexits++] = fn; return 0; }
void exit(int code)
{
	while (nexits > 0) { exits[--nexits](); }
	fflush(stdout); fflush(stderr);
	for (;;) { sys(SYS_EXIT, (unsigned long)code, 0, 0); }
}
// the command line: words between spaces, "..." a word with spaces in it (the quotes left out)
static void split_args(char *line, long len)
{
	long i = 0;
	g_argc = 1; g_argv[0] = progname;
	while (i < len && g_argc < 39)
	{
		while (i < len && (line[i] == ' ' || line[i] == '\t')) { i++; }
		if (i >= len || line[i] == '\n' || line[i] == '\r' || line[i] == 0) { break; }
		if (line[i] == '"')
		{
			g_argv[g_argc++] = &line[++i];
			while (i < len && line[i] != '"' && line[i] != '\n') { i++; }
		}
		else
		{
			g_argv[g_argc++] = &line[i];
			while (i < len && line[i] != ' ' && line[i] != '\t' && line[i] != '\n' && line[i] != '\r') { i++; }
		}
		if (i < len) { line[i++] = 0; }
	}
	g_argv[g_argc] = 0;
}
// where the hypervisor starts a vCPC: on its own stack at the top of its RAM, which is all zeros
// but for the boot block. The variables' starting values are in the read-only image after the code
// and are copied to where the variables live; nothing here may use a variable before that
void __attribute__((section(".entry"), noreturn, used)) vcpcEntry(void)
{
	const char *s = g_dataLoad; char *d = g_dataStart;
	while (d < g_dataEnd) { *d++ = *s++; }
	heap_init();
	files[0].used = 1; files[0].con = 1;
	files[1].used = 1; files[1].con = 1; files[1].out = outbufs[0];
	files[2].used = 1; files[2].con = 1; files[2].out = outbufs[1];
	fs_init();
	memcpy(argline, BOOT->strArgs, ARGS_MAX); argline[ARGS_MAX] = 0;
	split_args(argline, (long)strlen(argline));
	exit(main(g_argc, g_argv));
	for (;;) { }
}
