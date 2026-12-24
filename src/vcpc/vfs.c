// vfs.c - see vfs.h. The host's files go through stdio and compat.h's folders. A set's files:
//   - the tree is kept here (a folder's entries are read from the set the first time it is looked
//     in, then kept in step with every change), so a look-up reads nothing
//   - a file that is opened is read whole (its rolling hash checked) and kept while it is open;
//     writes go to that copy, and the file is put back into the set when its last handle closes
//     (the new blob first, then the old one overwritten with noise) - a hardfile holds whole blobs
//   - a rename is the content put under the new name and the old one deleted
// © 2026 Cyborg Unicorn Pty Ltd - MIT License
#if !defined(_WIN32) && !defined(VCPC_AMIGA) && !defined(VCPC_CNODE)   // <--- CHANGED
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "compat.h"
#include "hf.h"
#include "vfs.h"

typedef struct Node
{
	char name[64];
	int folder, listed;
	long record, length, mtime;
	struct Node *parent, *child, *next;
	unsigned char *buf; long len, cap; int dirty, refs;         // while it is open
	int gone;                                                   // deleted while open: out of the set and the tree, kept until it is closed
} Node;

struct VFile { FILE *host; Node *n; int write; };
struct VDir { DIR *host; Node *at; };

static Hf *set = NULL;
static HfRom *set_image = NULL;
static HfCodec set_codec;
static Node set_root;

static int in_set(const char *p) { return strncmp(p, VF_SET, sizeof VF_SET - 1) == 0; }
int vf_mounted(void) { return set != NULL; }

int vf_mount(const char *base, const char *image, char **roms, int nroms)
{
	int i;
	if (set) { return 1; }
	if (!(set_image = hf_rom_load(image))) { fprintf(stderr, "vcpc: no hardfile image %s (a file of 5120 bytes or more)\n", image); return 0; }
	if (!hf_rom_complete(set_image)) { fprintf(stderr, "vcpc: %s lacks a byte value in its first 64K - not a hardfile image\n", image); return 0; }
	set_codec.nroms = 0;
	for (i = 0; i < nroms && i < 3; i++)
	{
		if (!(set_codec.roms[i] = hf_rom_load(roms[i]))) { fprintf(stderr, "vcpc: no data image %s\n", roms[i]); return 0; }
		set_codec.nroms++;
	}
	if (!(set = hf_open(base, 1048576L, set_image, 0))) { fprintf(stderr, "vcpc: the set %s (.hfd, .hfi) does not open with %s\n", base, image); return 0; }
	memset(&set_root, 0, sizeof set_root);
	set_root.folder = 1;
	return 1;
}

static void node_free(Node *n)
{
	Node *c = n->child, *nx;
	while (c) { nx = c->next; node_free(c); c = nx; }
	free(n->buf);
	if (n != &set_root) { free(n); }
}
// a folder's entries, read from the set the first time
static void node_list(Node *f)
{
	HfEntry *l; int n, i; Node *last = NULL;
	if (f->listed || !f->folder) { return; }
	f->listed = 1;
	n = hf_list_at(set, f->record, &set_codec, &l);
	for (i = 0; i < n; i++)
	{
		Node *c;
		if (l[i].unreadable || strlen(l[i].name) > 63) { continue; }   // (not this node's data images, or a name CP/M cannot have)
		c = (Node *)calloc(1, sizeof(Node));
		if (!c) { break; }
		snprintf(c->name, sizeof c->name, "%s", l[i].name);
		c->folder = l[i].folder; c->record = l[i].record; c->length = l[i].length; c->mtime = l[i].modified; c->parent = f;
		if (last) { last->next = c; } else { f->child = c; }
		last = c;
	}
	if (n >= 0) { free(l); }
}
static Node *node_child(Node *f, const char *name)
{
	Node *c;
	node_list(f);
	for (c = f->child; c; c = c->next) { if (strcmp(c->name, name) == 0) { return c; } }
	return NULL;
}
// a set path's node; with parent, the folder it is (or would be) in and its last part
static Node *node_find(const char *path, Node **parent, char *last)
{
	const char *p = path + sizeof VF_SET - 1; Node *n = &set_root, *up = NULL; char part[64]; int k = 0;
	if (last) { last[0] = 0; }
	for (; ; p++)
	{
		if (*p == '/' || *p == 0)
		{
			if (k > 0)
			{
				part[k] = 0; k = 0;
				if (!n) { if (parent) { *parent = NULL; } return NULL; }       // (a part under one that is not there)
				up = n; n = n->folder ? node_child(n, part) : NULL;
				if (last) { snprintf(last, 64, "%s", part); }
			}
			if (*p == 0) { break; }
		}
		else if (k < 63) { part[k++] = *p; }
	}
	if (parent) { *parent = up; }
	return n;
}
static void node_add(Node *f, Node *c)
{
	Node *l = f->child;
	c->parent = f; c->next = NULL;
	if (!l) { f->child = c; return; }
	while (l->next) { l = l->next; }
	l->next = c;
}
static void node_remove(Node *c)
{
	Node *f = c->parent, *l;
	if (f->child == c) { f->child = c->next; }
	else { for (l = f->child; l && l->next != c; l = l->next) { } if (l) { l->next = c->next; } }
	c->next = NULL;
	node_free(c);
}
// an open file's copy put back into the set: the new blob first, then the old one deleted
static int node_store(Node *n)
{
	long rec;
	if (!n->dirty || n->gone) { return 1; }
	rec = hf_put_at(set, n->parent->record, n->name, 0, n->buf ? n->buf : (const unsigned char *)"", n->len, &set_codec);
	if (rec < 0) { fprintf(stderr, "vcpc: %s not written to the set: %s\n", n->name, hf_error(set)); return 0; }
	if (n->record > 0) { hf_delete_at(set, n->parent->record, n->record); }
	n->record = rec; n->length = n->len; n->mtime = (long)time(NULL); n->dirty = 0;
	return 1;
}
static void sync_under(Node *f) { Node *c; for (c = f->child; c; c = c->next) { if (c->folder) { sync_under(c); } else if (c->refs > 0) { node_store(c); } } }
void vf_sync(void) { if (set) { sync_under(&set_root); } }
void vf_unmount(void)
{
	int i;
	if (!set) { return; }
	vf_sync();
	hf_close(set); set = NULL;
	node_free(&set_root); memset(&set_root, 0, sizeof set_root);
	for (i = 0; i < set_codec.nroms; i++) { hf_rom_free(set_codec.roms[i]); }
	set_codec.nroms = 0;
	hf_rom_free(set_image); set_image = NULL;
}

VFile *vf_open(const char *path, int write, int create)
{
	VFile *f = (VFile *)calloc(1, sizeof(VFile)); Node *n, *up; char last[64];
	if (!f) { return NULL; }
	f->write = write;
	if (!in_set(path))
	{
		f->host = fopen(path, create ? "w+b" : (write ? "r+b" : "rb"));
		if (!f->host) { free(f); return NULL; }
		return f;
	}
	if (!set) { free(f); return NULL; }
	n = node_find(path, &up, last);
	if (n && n->folder) { free(f); return NULL; }
	if (!n)
	{
		if (!create || !up || !up->folder || !last[0]) { free(f); return NULL; }
		n = (Node *)calloc(1, sizeof(Node));
		if (!n) { free(f); return NULL; }
		snprintf(n->name, sizeof n->name, "%s", last);
		node_add(up, n);
		n->dirty = 1; n->refs = 1;
		if (!node_store(n)) { node_remove(n); free(f); return NULL; }      // (an empty file is in the set from now)
		f->n = n;
		return f;
	}
	if (n->refs == 0)
	{
		long len = 0; unsigned char *b = create ? (unsigned char *)calloc(1, 1) : hf_get_at(set, n->record, &set_codec, &len);
		if (!b) { free(f); return NULL; }                                  // (it fails its hash, or these are not its data images)
		n->buf = b; n->len = len; n->cap = len > 0 ? len : 1; n->dirty = create ? 1 : 0;
	}
	else if (create) { n->len = 0; n->dirty = 1; }
	n->refs++;
	f->n = n;
	return f;
}
long vf_size(VFile *f)
{
	long n;
	if (f->n) { return f->n->len; }
	fseek(f->host, 0, SEEK_END); n = ftell(f->host);
	return n < 0 ? 0 : n;
}
long vf_read(VFile *f, long at, void *buf, long n)
{
	if (f->n)
	{
		if (at < 0 || at >= f->n->len) { return 0; }
		if (n > f->n->len - at) { n = f->n->len - at; }
		memcpy(buf, f->n->buf + at, (size_t)n);
		return n;
	}
	if (fseek(f->host, at, SEEK_SET) != 0) { return 0; }
	return (long)fread(buf, 1, (size_t)n, f->host);
}
long vf_write(VFile *f, long at, const void *buf, long n)
{
	Node *x = f->n;
	if (!f->write || at < 0 || n < 0) { return 0; }
	if (x)
	{
		if (at + n > x->cap)
		{
			long cap = x->cap * 2; unsigned char *b;
			if (cap < at + n) { cap = at + n; }
			if (cap < 4096) { cap = 4096; }
			b = (unsigned char *)realloc(x->buf, (size_t)cap);
			if (!b) { return 0; }
			x->buf = b; x->cap = cap;
		}
		if (at > x->len) { memset(x->buf + x->len, 0, (size_t)(at - x->len)); }
		memcpy(x->buf + at, buf, (size_t)n);
		if (at + n > x->len) { x->len = at + n; }
		x->dirty = 1;
		return n;
	}
	if (fseek(f->host, at, SEEK_SET) != 0) { return 0; }
	return (long)fwrite(buf, 1, (size_t)n, f->host);
}
void vf_flush(VFile *f) { if (f->host) { fflush(f->host); } }
void vf_close(VFile *f)
{
	if (!f) { return; }
	if (f->host) { fclose(f->host); }
	else if (f->n && --f->n->refs <= 0)
	{
		f->n->refs = 0;
		node_store(f->n);
		free(f->n->buf); f->n->buf = NULL; f->n->cap = 0; f->n->len = 0;
		if (f->n->gone) { free(f->n); }
	}
	free(f);
}
int vf_stat(const char *path, VStat *st)
{
	struct stat sb; Node *n;
	if (!in_set(path))
	{
		if (stat(path, &sb) != 0) { return 0; }
		st->dir = S_ISDIR(sb.st_mode) ? 1 : 0; st->size = (long)sb.st_size; st->mtime = (long)sb.st_mtime;
		return 1;
	}
	if (!set || !(n = node_find(path, NULL, NULL))) { return 0; }
	st->dir = n->folder; st->size = n->refs > 0 ? n->len : n->length; st->mtime = n->mtime;
	return 1;
}
VDir *vf_opendir(const char *path)
{
	VDir *d = (VDir *)calloc(1, sizeof(VDir)); Node *n;
	if (!d) { return NULL; }
	if (!in_set(path))
	{
		if (!(d->host = opendir(path))) { free(d); return NULL; }
		return d;
	}
	if (!set || !(n = node_find(path, NULL, NULL)) || !n->folder) { free(d); return NULL; }
	node_list(n);
	d->at = n->child;
	return d;
}
const char *vf_readdir(VDir *d)
{
	struct dirent *de; const char *nm;
	if (d->host) { de = readdir(d->host); return de ? de->d_name : NULL; }
	if (!d->at) { return NULL; }
	nm = d->at->name; d->at = d->at->next;
	return nm;
}
void vf_closedir(VDir *d) { if (d) { if (d->host) { closedir(d->host); } free(d); } }
int vf_mkdir(const char *path)
{
	Node *n, *up; char last[64]; long rec;
	if (!in_set(path)) { return make_dir(path); }
	if (!set) { return -1; }
	n = node_find(path, &up, last);
	if (n || !up || !up->folder || !last[0]) { return -1; }
	rec = hf_put_at(set, up->record, last, 1, NULL, 0, &set_codec);
	if (rec < 0) { return -1; }
	n = (Node *)calloc(1, sizeof(Node));
	if (!n) { return -1; }
	snprintf(n->name, sizeof n->name, "%s", last);
	n->folder = 1; n->listed = 1; n->record = rec; n->mtime = (long)time(NULL);
	node_add(up, n);
	return 0;
}
int vf_unlink(const char *path)
{
	Node *n;
	if (!in_set(path)) { return remove(path); }
	if (!set || !(n = node_find(path, NULL, NULL)) || n->folder) { return -1; }
	if (n->record > 0 && !hf_delete_at(set, n->parent->record, n->record)) { return -1; }
	if (n->refs > 0)                                                        // open (ERA looks at a file before it deletes it): as on Unix,
	{                                                                       // gone from the folder now, its handles good until they close
		Node *f = n->parent, *l;
		if (f->child == n) { f->child = n->next; }
		else { for (l = f->child; l && l->next != n; l = l->next) { } if (l) { l->next = n->next; } }
		n->next = NULL; n->parent = NULL; n->gone = 1; n->dirty = 0;
		return 0;
	}
	node_remove(n);
	return 0;
}
int vf_rmdir(const char *path)
{
	Node *n;
	if (!in_set(path)) { return rmdir(path); }
	if (!set || !(n = node_find(path, NULL, NULL)) || !n->folder || n == &set_root) { return -1; }
	node_list(n);
	if (n->child) { return -1; }                                            // (not empty)
	if (!hf_delete_at(set, n->parent->record, n->record)) { return -1; }
	node_remove(n);
	return 0;
}
int vf_rename(const char *from, const char *to)
{
	Node *n, *up, *t, *old, *l; char last[64]; unsigned char *b; long len = 0, rec, oldrec;
	if (!in_set(from) && !in_set(to)) { return rename(from, to); }
	if (!set || !in_set(from) || !in_set(to)) { return -1; }
	n = node_find(from, NULL, NULL);
	t = node_find(to, &up, last);
	if (!n || n->folder || t || !up || !up->folder || !last[0]) { return -1; }
	// the content (the open copy when it is open: a program may rename a file it holds), put under the new name
	if (n->refs > 0) { b = n->buf; len = n->len; }
	else if (!(b = hf_get_at(set, n->record, &set_codec, &len))) { return -1; }
	rec = hf_put_at(set, up->record, last, 0, b ? b : (const unsigned char *)"", len, &set_codec);
	if (n->refs == 0) { free(b); }
	if (rec < 0) { return -1; }
	old = n->parent; oldrec = n->record;
	if (oldrec > 0) { hf_delete_at(set, old->record, oldrec); }
	if (old->child == n) { old->child = n->next; }
	else { for (l = old->child; l && l->next != n; l = l->next) { } if (l) { l->next = n->next; } }
	snprintf(n->name, sizeof n->name, "%s", last);
	n->record = rec; n->length = len; n->dirty = 0;
	node_add(up, n);
	return 0;
}
