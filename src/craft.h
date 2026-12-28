// craft.h: every type and function the modules share.
#ifndef CRAFT_H
#define CRAFT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>

// ---- util.c: memory, buffers, files, locks
typedef struct {
    char *p;
    size_t len, cap;
} Buf; // always NUL terminated once used

typedef struct {
    char **v;
    size_t n, cap;
} Strs;

typedef struct {
    uint8_t b[20];
} Oid;

_Noreturn void die(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void warn(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xfmt(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#define GROW(a, n, cap)                               \
    do {                                              \
        if ((n) >= (cap)) {                           \
            (cap) = (cap) ? (cap) * 2 : 16;           \
            (a) = xrealloc((a), (cap) * sizeof *(a)); \
        }                                             \
    } while (0)
void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);
void buf_fmt(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void buf_free(Buf *b);
void strs_add(Strs *s, const char *str);
void strs_sort(Strs *s);
void strs_free(Strs *s);

bool read_file(const char *path, Buf *out); // false if it does not exist
void write_all(int fd, const void *p, size_t n);
void sync_fd(int fd);
void sync_dir_of(const char *path);
void make_parents(const char *path);
void remove_file(const char *path); // fine if already gone
void rename_file(const char *from, const char *to);
int temp_file(char *path); // mkstemp, removed again on failure
void doom(const char *path); // remove this file if we stop before temp_done
void temp_done(const char *path);
void remove_tree(const char *path, bool top); // and everything in it; top: the directory itself too
void fault(void); // a point where the crash test may stop the program

typedef struct {
    char path[1024], lock[1032];
    int fd;
} Lock;

void lock_take(Lock *l, const char *path);             // creates path.lock or dies
void lock_commit(Lock *l, const void *data, size_t n); // write, sync, rename over path
void lock_drop(Lock *l);

static inline uint32_t get32(const void *v) {
    const uint8_t *p = v;
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static inline void put32(void *v, uint32_t x) {
    uint8_t *p = v;
    p[0] = x >> 24;
    p[1] = x >> 16;
    p[2] = x >> 8;
    p[3] = x;
}

// ---- object.c: names, loose objects, the object database
typedef enum { T_NONE, T_COMMIT, T_TREE, T_BLOB, T_TAG, T_OFS = 6, T_REF = 7 } Type;

extern const Oid ZERO;
const char *type_name(Type t);
Type type_from(const char *s);
char *hex(const Oid *o);           // rotating static buffers
bool unhex(const char *s, Oid *o); // needs 40 lower-case digits
int oid_cmp(const Oid *a, const Oid *b);
#define oid_eq(a, b) (oid_cmp((a), (b)) == 0)
#define is_zero(a) oid_eq((a), &ZERO)
void sha1(const void *p, size_t n, Oid *out);
void hash_object(Type t, const void *p, size_t n, Oid *out);
void deflate_buf(const void *p, size_t n, int level, Buf *out);
bool odb_has(const Oid *o);
bool odb_read(const Oid *o, Type *t, Buf *out);   // checks the hash; false if missing, dies if corrupt
void odb_need(const Oid *o, Type want, Buf *out); // dies unless present with that type
void odb_write(Type t, const void *p, size_t n, Oid *out);
size_t odb_size(const Oid *o);
void odb_flush(void);                      // make every new object durable
int odb_prefix(const char *pre, Oid *out); // number of matches, 0, 1 or 2
bool loose_parse(const uint8_t *z, size_t zn, Type *t, Buf *out);
void loose_each(void (*fn)(const Oid *, const char *path, void *), void *ctx);

typedef struct {
    Oid *k;
    uint64_t *v;
    uint8_t *used;
    size_t n, cap;
} OidMap;

uint64_t *map_get(OidMap *m, const Oid *o);        // NULL if absent
bool map_put(OidMap *m, const Oid *o, uint64_t v); // true if new
void map_free(OidMap *m);

// ---- delta.c
bool delta_apply(const uint8_t *base, size_t bn, const uint8_t *d, size_t dn, Buf *out);
typedef struct DeltaIndex DeltaIndex;
DeltaIndex *delta_index(const uint8_t *base, size_t n);
void delta_index_free(DeltaIndex *x);
bool delta_make(const DeltaIndex *x, const uint8_t *t, size_t tn, size_t max, Buf *out);

// ---- pack.c
typedef struct {
    Oid oid;
    Type type;
    uint32_t name;
    size_t size;
} PackItem;

bool pack_has(const Oid *o);
bool pack_read(const Oid *o, Type *t, Buf *out);
size_t pack_size(const Oid *o); // without unpacking it; SIZE_MAX if absent
int pack_prefix(const char *pre, Oid *out);
void pack_each(void (*fn)(const Oid *, void *), void *ctx);
void packs_reload(void);
int packs_verify(void); // damaged pack or index files, by their checksums
size_t pack_write(PackItem *it, size_t n, int fd, Oid *sum, char *idx_tmp, size_t *deltas); // bytes written
bool pack_index(const char *path, char *err, size_t errn, Buf *idx, Oid *sum, uint32_t *count);
void pack_install(const char *tmp); // check a received pack, index it, add it
void gc(void);
uint32_t name_hash(const char *s);

// ---- index.c
typedef struct {
    uint32_t cs, cn, ms, mn, dev, ino, uid, gid, size;
} Stat;

typedef struct {
    Stat st;
    uint32_t mode;
    Oid oid;
    uint8_t stage;
    char *path;
} Entry;

typedef struct {
    Entry *e;
    size_t n, cap;
    int64_t ts, tn;
} Index;

bool index_parse(const uint8_t *p, size_t n, Index *ix, const char **err);
void index_load(Index *ix);
void index_save(Index *ix); // through a lock taken by index_lock
void index_lock(void);
void index_free(Index *ix);
Entry *index_find(Index *ix, const char *path, int stage);
Entry *index_put(Index *ix, const char *path, uint32_t mode, const Oid *o, int stage);
void index_del(Index *ix, const char *path); // every stage
bool index_has_dir(Index *ix, const char *dir);
bool index_conflicts(Index *ix);
void stat_fill(Stat *s, const struct stat *st);

// ---- tree.c
typedef struct {
    uint32_t mode;
    Oid oid;
    const char *name;
} TreeEnt;

bool tree_next(const uint8_t **p, const uint8_t *end,
               TreeEnt *e); // false at the end or if malformed (then *p != end)

typedef struct {
    char *path;
    uint32_t am, bm;
    Oid a, b;
} Change; // mode 0: absent on that side

typedef struct {
    Change *v;
    size_t n, cap;
} Changes;

void tree_diff(const Oid *a, const Oid *b, Changes *out); // NULL is the empty tree
void changes_free(Changes *c);
Change *change_find(const Changes *c, const char *path);
void tree_to_index(const Oid *t, Index *ix);
void index_to_tree(Index *ix, Oid *out);
bool path_safe(const char *path);

// ---- refs.c
bool ref_name_ok(const char *name);
bool ref_read(const char *name, Oid *o); // follows symbolic refs
char *ref_target(const char *name);      // what a symbolic ref points at, or NULL
void ref_write(const char *name, const Oid *new, const Oid *old,
               const char *msg); // old: NULL any, ZERO must not exist
void ref_symbolic(const char *name, const char *target, const char *msg);
void ref_detach(const Oid *to, const char *msg); // HEAD names a commit instead of a branch
void ref_delete(const char *name);
void ref_each(const char *prefix, void (*fn)(const char *, const Oid *, void *), void *ctx);
void head_move(const Oid *old, const Oid *new,
               const char *msg); // the current branch, only if it is still at `old`
char *head_branch(void);         // short name, NULL if detached
void reflog_oids(void (*fn)(const Oid *, void *), void *ctx);
char *config_get(const char *key); // "user.name"; NULL if unset
void config_add(const char *text);

// ---- commit.c
typedef struct {
    Oid tree, *parent;
    int np;
    char *author, *committer, *msg;
    int64_t time;
    Buf raw;
} Commit;

bool commit_parse(Buf *raw, Commit *c); // takes ownership of raw
void commit_read(const Oid *o, Commit *c);
void commit_free(Commit *c);
char *ident(const char *who, int64_t when, const char *tz); // who: AUTHOR or COMMITTER
char *ident_log(void); // for the reflog, which works even before a name is set
void commit_make(const Oid *tree, const Oid *parents, int np, const char *author, const char *msg, Oid *out);
char *message_clean(const char *m);
bool rev_parse(const char *s, Oid *o);
void rev_commit(const char *s, Oid *o); // dies unless it names a commit
void peel(Oid *o, Type want);
size_t merge_bases(const Oid *a, const Oid *b, Oid **out);
bool is_ancestor(const Oid *a, const Oid *b);
void ahead_behind(const Oid *a, const Oid *b, size_t *ahead, size_t *behind);

typedef struct {
    Oid *v;
    size_t n, cap;
} Oids;

void oids_add(Oids *l, const Oid *o);
void history(const Oid *tips, size_t nt, const Oid *hide, size_t nh, size_t limit, bool topo,
             Oids *out); // newest first
void reachable(const Oid *want, size_t nw, const Oid *have, size_t nh, PackItem **out, size_t *n);
void show_date(const char *who, char *out, size_t cap);
void log_print(const Oids *l, bool oneline, bool graph, bool patch, bool color);

// ---- diff.c
typedef struct {
    size_t a0, a1, b0, b1;
} Hunk; // lines a0..a1 became b0..b1

typedef struct {
    const char *p;
    size_t n;
} Line;

typedef struct {
    Line *v;
    size_t n;
} Lines;

void lines_split(const char *p, size_t n, Lines *out);
size_t diff_lines(const Lines *a, const Lines *b, Hunk **out);
char *quote(const char *path); // C-style quotes if it has odd characters
bool looks_binary(const char *p, size_t n);
void diff_print(FILE *f, const char *path, uint32_t am, const Oid *ao, const Buf *a, uint32_t bm,
                const Oid *bo, const Buf *b, bool color);
void changes_print(FILE *f, const Changes *c, bool color);
void changes_stat(FILE *f, const Changes *c, bool color);

// ---- merge.c
int merge_text(const Buf *base, const Buf *ours, const Buf *theirs, const char *on, const char *tn, int deep,
               Buf *out); // conflicts

typedef struct {
    char *path;
    uint32_t mode[3];
    Oid oid[3];
} Conflict; // base, ours, theirs

typedef struct {
    Conflict *v;
    size_t n, cap;
} Conflicts;

void merge_trees(const Oid *base, const Oid *ours, const Oid *theirs, const char *on, const char *tn,
                 int deep, Oid *out, Conflicts *cf);
void merge_base_tree(const Oid *a, const Oid *b, Oid *out);

// ---- worktree.c
typedef enum { SAME, MODIFIED, DELETED, TYPECHANGE } State;

State file_state(Index *ix, Entry *e);
bool file_blob(const char *path, uint32_t *mode, Oid *o, Buf *data, Stat *st, bool store);
void checkout_tree(const Oid *from, const Oid *to, Index *ix,
                   bool force); // changes files and ix; caller saves
void write_entry(const char *path, uint32_t mode, const Oid *o, Stat *st);
void untracked(Index *ix, Strs *out, bool collapse, const char *under);
bool ignored(const char *path, bool dir);
void status_print(Index *ix, bool brief, bool color);

// ---- remote.c
void http_clone(const char *url, const char *dir);
void http_fetch(const char *remote, bool quiet);
void http_push(const char *remote, const char *branch, bool force);

// ---- main.c
void repo_init(const char *dir, const char *branch);
void repo_check(void);
#endif
