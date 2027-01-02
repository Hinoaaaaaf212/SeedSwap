// SPDX-License-Identifier: MIT
// Reads and writes NSD and NCD files. SPEC.md describes the formats.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    NSD_OK = 0,
    NSD_IO = -1,       // a read or write callback failed
    NSD_MEMORY = -2,
    NSD_DAMAGED = -3,  // the file breaks the format's rules
    NSD_INPUT = -4,    // the caller asked for something the format can't hold
    NSD_ZSTD = -5,
    NSD_CANCELLED = -6,
};

const char *nsdError(int rc);

#define NSD_PREFIX_SIZE 0x4000
#define NSD_MAX_SECTIONS 16
#define NSD_MIN_EXPONENT 14
#define NSD_MAX_EXPONENT 20

// Every writer should use these and the bundled zstd, so that the same content gives the same bytes.
#define NSD_DEFAULT_EXPONENT 18
#define NSD_DEFAULT_LEVEL 3

// Bytes that can be read from any offset. read returns 0 if it gave all n bytes.
typedef struct {
    int (*read)(void *ctx, uint64_t offset, void *out, size_t n);
    void *ctx;
    uint64_t size;
} NsdSource;

// The writer calls write from another thread than the one that reads its sources, but never twice at once.
typedef struct {
    int (*write)(void *ctx, uint64_t offset, const void *data, size_t n);
    void *ctx;
} NsdSink;

typedef struct {
    uint8_t b[16];
} NsdId;

// Ranges -------------------------------------------------------------------------------------------------------------

// The part of an image from `image` to the next range's start. It comes from the base if from_patch is 0.
typedef struct {
    uint64_t image, source;
    uint32_t from_patch;
} NsdRange;

typedef struct {
    NsdRange *list;
    size_t count;
    uint64_t image_size, patch_size;
} NsdRanges;

// Finds what image shares with base. sha256 receives the hash of the whole image. progress can be NULL. It is called about once per
// MiB, with total being the size of both, and stops the search by returning false.
typedef bool (*NsdProgress)(void *ctx, uint64_t done, uint64_t total);
// index is the base's, or NULL to read the base for it first.
typedef struct NsdIndex NsdIndex;
int nsdMatch(const NsdSource *base, const NsdIndex *index, const NsdSource *image, NsdRanges *out, uint8_t sha256[32], NsdProgress progress, void *ctx);
void nsdRangesFree(NsdRanges *ranges);

// What nsdMatch has to know about a base. It is fed all of the image, in order, and can be used once it has size bytes.
int nsdIndexOpen(NsdIndex **index, uint64_t size);
int nsdIndexFeed(NsdIndex *index, const uint8_t *data, size_t n);
void nsdIndexFree(NsdIndex *index);

// PFS0 ---------------------------------------------------------------------------------------------------------------

typedef struct {
    const char *name;
    uint64_t offset, size;  // offset is from the start of the PFS0
} NsdFile;

typedef struct {
    char *names;
    NsdFile *files;
    uint32_t count;
} NsdPfs0;

int nsdPfs0Open(const NsdSource *source, NsdPfs0 *out);
void nsdPfs0Free(NsdPfs0 *pfs0);

// A PFS0 made of files, laid out as SPEC.md says. The names and sources must outlive it.
typedef struct {
    uint8_t *header;
    uint64_t header_size;
    NsdSource *files;
    uint64_t *offsets;
    uint32_t count;
    NsdSource source;
} NsdPfs0Builder;

int nsdPfs0Build(const char *const *names, const NsdSource *files, uint32_t count, NsdPfs0Builder *out);
void nsdPfs0BuilderFree(NsdPfs0Builder *builder);

// Code infos ---------------------------------------------------------------------------------------------------------

// What the console checks a program's code with: the signature of its NCA header (0x180), the hash that signs (0x20), and 1 (4).
#define NSD_CODE_INFO_SIZE 0x1A4

// Whether it is signed by the key in this ExeFS's main.npdm. NSD_DAMAGED if not.
int nsdCodeInfoCheck(const NsdSource *exefs, const uint8_t info[NSD_CODE_INFO_SIZE]);

// Writing ------------------------------------------------------------------------------------------------------------

typedef enum { NsdKind_Pfs0 = 1, NsdKind_RomFs = 2, NsdKind_Patch = 3 } NsdKind;

typedef struct {
    NsdKind kind;
    uint32_t index;
    NsdSource image;  // the whole section as it is read, for a patch too
    NsdId base_id;    // for a patch
    uint32_t base_index;
    NsdSource base;
    uint32_t later_patches;  // for a RomFS: how many patches over it will be added later. It is indexed for them while it is written
} NsdSectionInput;

typedef struct {
    uint8_t prefix[NSD_PREFIX_SIZE];
    uint64_t raw_size;
    NsdSectionInput sections[NSD_MAX_SECTIONS];
    uint32_t section_count;
} NcdInput;

typedef struct {
    NsdId id;
    uint32_t section, uses;
    NsdIndex *index;
} NsdKept;

typedef struct {
    NsdSink sink;
    int level, threads;
    unsigned exponent;
    uint32_t count, done;
    uint64_t names_size, data, at;
    char *names;
    uint64_t *offsets, *sizes;
    uint32_t *name_offsets;
    NsdKept *kept;  // the indexes of bases, until their last patch
    uint32_t kept_count;
    // Can be set once the writer is open. It is called with the bytes done of the entry that is being added, first while its patches
    // are looked for and then while it is written. Returning false stops the writer.
    NsdProgress progress;
    void *progress_ctx;
    bool matching;  // which of the two it is
} NsdWriter;

// names are the entries' names, in the order they will be added.
int nsdWriterOpen(NsdWriter *w, NsdSink sink, const char *const *names, uint32_t count, unsigned exponent, int level, int threads);
int nsdWriterAdd(NsdWriter *w, const NcdInput *input);
// The same for an entry whose name ends with .codeinfo. Those come after all contents.
int nsdWriterAddCodeInfo(NsdWriter *w, const uint8_t info[NSD_CODE_INFO_SIZE]);
// Adds an entry of another NSD as it is.
int nsdWriterCopy(NsdWriter *w, const NsdSource *entry);
// Writes the container's header, so the file isn't an NSD until this succeeds.
int nsdWriterClose(NsdWriter *w);
void nsdWriterFree(NsdWriter *w);

// Reading ------------------------------------------------------------------------------------------------------------

typedef struct Ncd Ncd;

typedef struct {
    NsdKind kind;
    uint32_t index;
    uint8_t sha256[32];
    uint64_t stored_size;  // in the decompressed body
    NsdSource image;       // the section as it is read. A patch's needs ncdSetBase first.
    NsdId base_id;         // for a patch
    uint32_t base_index;
    uint64_t base_size, patch_size;
    size_t range_count;
} NcdSection;

struct Ncd {
    NsdSource source;
    uint64_t raw_size, body_size;
    uint8_t prefix_sha256[32];
    unsigned exponent;
    uint32_t block_count, section_count;
    NcdSection sections[NSD_MAX_SECTIONS];
    struct NcdState *state;
};

// Opening allocates everything reading needs, so reads allocate nothing. An Ncd serves one thread at a time, and it must
// not move while its sections are in use.
int ncdOpen(Ncd *ncd, NsdSource source);
int ncdReadPrefix(const Ncd *ncd, uint8_t prefix[NSD_PREFIX_SIZE]);
// Whether every reserved field and padding byte is zero, and no byte is outside of what the format has.
bool ncdIsClean(const Ncd *ncd);
int ncdSetBase(Ncd *ncd, uint32_t section, NsdSource base);
void ncdClose(Ncd *ncd);

int nsdRead(const NsdSource *source, uint64_t offset, void *out, size_t n);
int nsdHash(const NsdSource *source, uint8_t sha256[32]);

// Part of another source. The slice must outlive the source it gives.
typedef struct {
    NsdSource of;
    uint64_t offset;
} NsdSlice;
NsdSource nsdSlice(NsdSlice *slice, NsdSource of, uint64_t offset, uint64_t size);

// Content records ----------------------------------------------------------------------------------------------------

enum { NsdMeta_Application = 0x80, NsdMeta_Patch = 0x81, NsdMeta_AddOnContent = 0x82, NsdMeta_DataPatch = 0x84 };
enum {
    NsdContent_Meta,
    NsdContent_Program,
    NsdContent_Data,
    NsdContent_Control,
    NsdContent_HtmlDocument,
    NsdContent_LegalInformation,
    NsdContent_DeltaFragment,
};

typedef struct {
    NsdId id;
    uint64_t size;
    uint8_t attributes, type, id_offset;
} NsdContent;

typedef struct {
    NsdId meta;  // the Meta content it is from. nsdOpen sets it
    uint64_t id;
    uint64_t base_id;  // the record this one updates, or 0
    uint32_t version;
    uint8_t type, platform;
    uint32_t count;
    NsdContent *contents;
} NsdRecord;

int nsdRecordParse(const uint8_t *cnmt, size_t size, NsdRecord *out);
void nsdRecordFree(NsdRecord *record);
// The order records have in a file: the base, its updates, then each add-on with its updates. For qsort.
int nsdRecordOrder(const NsdRecord *a, const NsdRecord *b);
// Puts the records and the contents in the order SPEC.md gives a file. Each record's meta must be set.
void nsdFileOrder(NsdRecord *records, uint32_t record_count, NsdId *contents, uint32_t count);

// Whether an image's header and tables are those of a RomFS that fits in it. NSD_DAMAGED if not, as for a base with holes.
int nsdRomFsCheck(const NsdSource *image);
// Where a file's data is in a RomFS that passed the check, by its path. False if it has no such file.
bool nsdRomFsFind(const NsdSource *image, const char *path, uint64_t *offset, uint64_t *size);

// Calls each for every file of a RomFS that passed the check, in the order of its table, until it returns anything but NSD_OK.
typedef int (*NsdFileEach)(void *ctx, const char *path, uint64_t offset, uint64_t size);
int nsdRomFsEach(const NsdSource *image, NsdFileEach each, void *ctx);

// Builds the RomFS image of a tree, as Nintendo's tools do. Paths start with a slash and have none at the end. Every folder but the
// root has its own entry. It sorts the list. The image is freed by the caller.
typedef struct {
    const char *path;
    const void *data;  // NULL for a folder
    uint64_t size;
    bool folder;
} NsdTreeEntry;
int nsdRomFsBuild(NsdTreeEntry *entries, uint32_t count, uint8_t **image, uint64_t *size);

// Whole files --------------------------------------------------------------------------------------------------------

typedef struct {
    NsdId id;
    bool meta;
    NsdSlice slice;
    Ncd ncd;
    const NsdContent *content;  // from the record that lists it, or NULL for a Meta content
    bool has_code_info;         // for a Program
    uint8_t code_info[NSD_CODE_INFO_SIZE];
} NsdEntry;

typedef struct {
    NsdSource source;
    NsdPfs0 pfs0;
    NsdEntry *entries;
    uint32_t count;
    NsdRecord *records;  // one for each Meta content, in nsdRecordOrder's order
    uint32_t record_count;
} Nsd;

// Opens every entry, gives each patch its base, and checks that the file is complete. If it isn't, problem says why.
int nsdOpen(Nsd *nsd, NsdSource source, char problem[256]);
void nsdClose(Nsd *nsd);
NsdEntry *nsdFind(const Nsd *nsd, const NsdId *id);
// ncdIsClean for the container around the entries.
bool nsdIsClean(const Nsd *nsd);

// The text whose SHA-256 is a record's dump hash, as SPEC.md gives it. The caller frees it.
int nsdRecordText(const Nsd *nsd, const NsdRecord *record, char **text);

// The record a Meta content's PFS0 holds.
int nsdRecordRead(const NsdSource *pfs0, NsdRecord *out);
// The content that one of an update's contents can be a patch over: the same kind for the same program, in the record it
// updates. NULL if there is none.
const NsdContent *nsdBaseOf(const NsdRecord *records, uint32_t count, const NsdRecord *update, const NsdContent *content);

void nsdIdText(const NsdId *id, char out[33]);
bool nsdIdParse(const char *text, NsdId *out);

#ifdef __cplusplus
}
#endif
