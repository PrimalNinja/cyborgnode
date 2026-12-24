// cnlib.h - the C library the vCPC needs as a Cyborg Node environment (ring 2): files and folders
// in its own RAM over CyborgOS's read-only image, memory from its own RAM, and the console and the
// clock asked of the hypervisor. There is no other library under the program: this and softsf.c
// are all of it. include/'s stdio.h, stdlib.h ... are this one file.
// © 2026 Cyborg Unicorn Pty Ltd - MIT License
#ifndef VCPC_CNLIB_H
#define VCPC_CNLIB_H
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

typedef long ssize_t;
typedef long time_t;
typedef long off_t;

// ---- stdio
typedef struct CnFile FILE;
extern FILE *stdin, *stdout, *stderr;
#define EOF (-1)
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
FILE *fopen(const char *path, const char *mode);
int fclose(FILE *f);
size_t fread(void *buf, size_t size, size_t n, FILE *f);
size_t fwrite(const void *buf, size_t size, size_t n, FILE *f);
int fseek(FILE *f, long at, int whence);
long ftell(FILE *f);
int fflush(FILE *f);
char *fgets(char *s, int n, FILE *f);
int fputs(const char *s, FILE *f);
int fputc(int c, FILE *f);
int putchar(int c);
int puts(const char *s);
int printf(const char *fmt, ...);
int fprintf(FILE *f, const char *fmt, ...);
int sprintf(char *s, const char *fmt, ...);
int snprintf(char *s, size_t n, const char *fmt, ...);
int vsnprintf(char *s, size_t n, const char *fmt, va_list ap);
int sscanf(const char *s, const char *fmt, ...);
int remove(const char *path);
int rename(const char *from, const char *to);

// ---- stdlib
void *malloc(size_t n);
void *calloc(size_t n, size_t size);
void *realloc(void *p, size_t n);
void free(void *p);
int atoi(const char *s);
long atol(const char *s);
long strtol(const char *s, char **end, int base);
int abs(int v);
long labs(long v);
long long llabs(long long v);
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
int rand(void);
void srand(unsigned seed);
#define RAND_MAX 0x7FFFFFFF
void exit(int code);
int atexit(void (*fn)(void));
char *getenv(const char *name);

// ---- string
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
char *strcpy(char *d, const char *s);
char *strncpy(char *d, const char *s, size_t n);
char *strcat(char *d, const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
int strcasecmp(const char *a, const char *b);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *s, const char *f);
char *strtok(char *s, const char *sep);
char *strerror(int e);

// ---- ctype
int toupper(int c);
int tolower(int c);
int isalpha(int c);
int isdigit(int c);
int isalnum(int c);
int isspace(int c);
int isprint(int c);

// ---- time
struct tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; };
time_t time(time_t *t);
struct tm *localtime(const time_t *t);
long clock(void);
#define CLOCKS_PER_SEC 1000

// ---- errno
extern int errno;
#define ENOENT 2
#define EAGAIN 35
#define EWOULDBLOCK 35
#define EINPROGRESS 36

// ---- folders and files' facts
struct dirent { char d_name[108]; };
typedef struct CnDir DIR;
DIR *opendir(const char *path);
struct dirent *readdir(DIR *d);
int closedir(DIR *d);
struct stat { long st_mode; long st_size; time_t st_mtime; };
#define S_IFDIR 0x4000
#define S_IFREG 0x8000
#define S_ISDIR(m) (((m) & S_IFDIR) != 0)
int stat(const char *path, struct stat *sb);
int mkdir(const char *path, int mode);
int rmdir(const char *path);
int unlink(const char *path);

// ---- what compat.h's Cyborg Node part is made of
long long cn_clock_ms(void);
void cn_sleep_ms(int ms);                   // the turn given up until ms have gone (or a key is typed for it)
void cn_yield(void);                        // the turn given up once
int cn_tty_read(unsigned char *b, int max); // typed bytes (none unless this vCPC has the console)
int cn_screen(const unsigned char *cells, int cols, int rows, int x, int y);   // 1: drawn on the screen (it has the console)
int cn_con_state(void);                     // bit 0: it has the console; the rest changes whenever who has it changes
void cn_con_next(void);                     // the console to the next vCPC
int cn_clone(char *id64);                   // "duplicate me", a full copy of this vCPC: 0 here (the copy's id in id64), 1 in the copy, -1 refused
int cn_like(char *id64, const char *args);  // "a like version of me": 0 (its id in id64), -1 refused; args: its command line (NULL: this one's)
void cn_node(const char *line, char *out, int max);   // a NODE command's line (list, new, dup id, like id, go id, kill id, net id on|off) asked of the hypervisor: the answer as text, its lines ended by \n. Only the control vCPC (0) is served; any other gets the refusal as its answer
const char *cn_id(void);                    // this vCPC's id
int cn_net_ask(const void *bytes, int n, void *reply, int max, int wait_ms);   // bytes to N on a connection of its own, and what N sends back: its length; 0 no answer in time; -1 no network (not given, or N is not running)
unsigned long cn_net_open(void);            // a connection to N, left open: its number, 0 none
int cn_net_send(unsigned long c, const void *bytes, int n);   // bytes on a connection: how many were taken, -1 refused
int cn_n_calls_refused(void);               // 1: N's own calls (take an event, give bytes, which port) are refused to this vCPC
int cn_keys(void);                          // how many keys M holds for this vCPC
unsigned long cn_key_create(unsigned long bytes);   // <--- NEW: M makes a key of this size itself: its handle, 0 refused
unsigned long cn_key_add(void);             // a new key (128K of this vCPC's own making) given to M: its handle, 0 refused
unsigned long cn_entropy(void);
long cn_heap_free(void);

// ---- sockets: there is no network yet (N is not built), so every call fails cleanly
struct in_addr { unsigned long s_addr; };
struct sockaddr { unsigned char sa_len, sa_family; char sa_data[14]; };
struct sockaddr_in { unsigned char sin_len, sin_family; unsigned short sin_port; struct in_addr sin_addr; char sin_zero[8]; };
typedef long socklen_t;
struct timeval { long tv_sec, tv_usec; };
typedef struct { unsigned long bits[2]; } fd_set;
#define FD_ZERO(s) ((s)->bits[0] = (s)->bits[1] = 0)
#define FD_SET(fd, s) ((s)->bits[(fd) >> 5] |= 1UL << ((fd) & 31))
#define FD_ISSET(fd, s) (((s)->bits[(fd) >> 5] >> ((fd) & 31)) & 1)
struct addrinfo { int ai_flags, ai_family, ai_socktype, ai_protocol; socklen_t ai_addrlen; struct sockaddr *ai_addr; char *ai_canonname; struct addrinfo *ai_next; };
#define AF_INET 2
#define SOCK_STREAM 1
#define IPPROTO_TCP 6
#define TCP_NODELAY 1
#define SOL_SOCKET 0xFFFF
#define SO_REUSEADDR 4
#define SO_ERROR 0x1007
#define INADDR_ANY 0UL
#define MSG_NOSIGNAL 0
#define MSG_DONTWAIT 0
#define htons(v) ((unsigned short)((((v) & 255) << 8) | (((v) >> 8) & 255)))
#define ntohs(v) htons(v)
#define htonl(v) ((((unsigned long)(v) & 255UL) << 24) | (((unsigned long)(v) & 0xFF00UL) << 8) | (((unsigned long)(v) >> 8) & 0xFF00UL) | (((unsigned long)(v) >> 24) & 255UL))
#define ntohl(v) htonl(v)
int socket(int domain, int type, int protocol);
int connect(int s, const struct sockaddr *a, socklen_t len);
int bind(int s, const struct sockaddr *a, socklen_t len);
int listen(int s, int backlog);
int accept(int s, struct sockaddr *a, socklen_t *len);
long send(int s, const void *buf, size_t n, int flags);
long recv(int s, void *buf, size_t n, int flags);
int setsockopt(int s, int level, int name, const void *val, socklen_t len);
int getsockopt(int s, int level, int name, void *val, socklen_t *len);
int select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv);
int getaddrinfo(const char *host, const char *service, const struct addrinfo *hints, struct addrinfo **res);
void freeaddrinfo(struct addrinfo *res);
#endif
