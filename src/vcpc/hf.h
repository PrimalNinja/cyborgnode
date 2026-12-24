// hf.h - a hardfile set (HARDFILE.md 1.8) in C: the vCPC's discs with no visible files.
// One store is <base>.hfd (data: noise and encoded blobs), <base>.hfi (the index: 84 byte records,
// every number written as addresses in the hardfile image) and <base>.hfm (the index's mirror).
// Ported from CyborgUnicorn.UNINTELLIGENCE's src/Hardfile.cs (with what it needs of ZOSCII.cs,
// Unsignal.cs, ZRollingHash.cs and ZRng.cs): the same bytes on disc, so a set made here opens there
// and the other way. Plain C: stdio, no 64 bit arithmetic (a set and a blob are below 2 GB here).
// What is not here yet is listed in docs/cyborgos-vcpc-amiga.md.
// © 2026 Cyborg Unicorn Pty Ltd - UNINTELLIGENCE SOFTWARE LICENSE v1.2
#ifndef VCPC_HF_H
#define VCPC_HF_H

#define HF_RECORD_SIZE 84
#define HF_UNIT_DEFAULT 1024
#define HF_NAME_MAX 256

typedef struct HfRom HfRom;             // a ZOSCII ROM: the hardfile image, or a data image
typedef struct Hf Hf;                   // an open set

// the data images: 0 ROMs stores blobs as given (pass-through), 1-3 is an UNSIGNAL chain over them
typedef struct { int nroms; HfRom *roms[3]; } HfCodec;

typedef struct
{
	char name[HF_NAME_MAX];
	int folder;
	long created, modified;             // unix seconds
	long length;                        // the content's length as the writer recorded it
	long record;
	int markedout, unreadable;
} HfEntry;

typedef struct { int bad_index, bad_mirror, bad_chains, bad_blobs, marked_out, orphans, bad_envelopes; long records, live; } HfReport;

HfRom *hf_rom_load(const char *path);                       // NULL: not there, or under 5120 bytes
HfRom *hf_rom_bytes(const unsigned char *data, long n);
void hf_rom_free(HfRom *rom);
int hf_rom_complete(const HfRom *rom);                      // 1: every byte value 0-255 is in its first 64K (an image must be)

void hf_rng_material(const unsigned char *data, long n);    // more material for the generator (the program's own file)

Hf *hf_create(const char *base, long size, long growth, HfRom *image, long unit);
Hf *hf_open(const char *base, long growth, HfRom *image, int readonly);
void hf_close(Hf *hf);
const char *hf_error(const Hf *hf);
long hf_last_written(const Hf *hf);
long hf_data_length(const Hf *hf);
long hf_free_bytes(const Hf *hf);

// by path ("" or "/" the root; parts split at / or \; names are matched exactly)
int hf_list(Hf *hf, const char *folder, const HfCodec *codec, HfEntry **out);     // the count (free(*out)), -1 no such folder
int hf_exists(Hf *hf, const char *path, const HfCodec *codec);
int hf_mkdir(Hf *hf, const char *path, const HfCodec *codec);
int hf_put(Hf *hf, const char *path, const unsigned char *bytes, long n, const HfCodec *codec);
unsigned char *hf_get(Hf *hf, const char *path, const HfCodec *codec, long *n);   // malloc'd (free it); NULL: none, or it fails its hash
int hf_delete(Hf *hf, const char *path, const HfCodec *codec);

// by record number (0 is the root): for a caller that keeps the tree itself
long hf_find(Hf *hf, const char *path, const HfCodec *codec);                     // -1 none
int hf_list_at(Hf *hf, long folder, const HfCodec *codec, HfEntry **out);
long hf_put_at(Hf *hf, long parent, const char *name, int folder, const unsigned char *bytes, long n, const HfCodec *codec);   // the new record, -1 failed
unsigned char *hf_get_at(Hf *hf, long record, const HfCodec *codec, long *n);
int hf_delete_at(Hf *hf, long parent, long record);

int hf_verify(Hf *hf, int files, HfReport *report);         // 1 clean
#endif
