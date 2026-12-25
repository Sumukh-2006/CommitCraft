// fuzz.c: feed damaged input to everything that reads bytes from outside. Built with memory checks, so any
// wrong access stops it. With libFuzzer it is guided by coverage; without, main() below makes random changes
// to real data.
#include "../src/craft.h"
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static jmp_buf back;

void fuzz_exit(int code) {
    (void)code;
    longjmp(back, 1);
} // die() lands here instead of ending the process

static void need(bool ok, const char *what) {
    if (!ok) {
        dprintf(2, "WRONG: %s\n", what);
        abort();
    }
}

static Buf A, B, D, E;

// Two texts from one input: the byte 0xff splits them.
static void halves(const uint8_t *p, size_t n, Buf *a, Buf *b) {
    const uint8_t *m = memchr(p, 0xff, n);
    size_t k = m ? (size_t)(m - p) : n;
    a->len = b->len = 0;
    buf_add(a, p, k);
    buf_add(b, p + k + (m != NULL), n - k - (m != NULL));
}

int LLVMFuzzerTestOneInput(const uint8_t *in, size_t n) {
    static int ready;
    if (!ready) {
        ready = 1;
        if (!getenv("FUZZ_LOUD")) stderr = fopen("/dev/null", "w");
    }
    if (!n) return 0;
    int kind = in[0] % 9;
    const uint8_t *p = in + 1;
    n--;
    uint8_t *own = malloc(n + 1);
    memcpy(own, p, n);
    p = own;
    own[n] = 0; // an exact copy, so reading past it is caught
    own = realloc(own, n ? n : 1);
    p = own;
    if (!setjmp(back)) switch (kind) {
        case 0: {
            Type t;
            D.len = 0;
            loose_parse(p, n, &t, &D);
            break;
        }
        case 1: {
            Type t;
            E.len = 0;
            deflate_buf(p, n, 1, &E);
            D.len = 0;
            if (loose_parse((uint8_t *)E.p, E.len, &t, &D)) need(D.len <= n, "loose size");
            break;
        }
        case 2: {
            halves(p, n, &A, &B);
            D.len = 0;
            delta_apply((uint8_t *)A.p, A.len, (uint8_t *)B.p, B.len, &D);
            break;
        }
        case 3: {
            const uint8_t *q = p;
            TreeEnt e;
            while (tree_next(&q, p + n, &e)) need(strlen(e.name) < n, "tree name");
            break;
        }
        case 4: {
            Buf raw = {0};
            Commit c;
            buf_add(&raw, p, n);
            if (commit_parse(&raw, &c)) {
                char d[80];
                show_date(c.author, d, sizeof d);
            }
            commit_free(&c);
            break;
        }
        case 5: {
            Index ix = {0};
            const char *err;
            if (n >= 20) {
                sha1(p, n - 20, (Oid *)(own + n - 20));
            }
            if (index_parse(p, n, &ix, &err))
                for (size_t i = 0; i < ix.n; i++) need(path_safe(ix.e[i].path), "index path");
            index_free(&ix);
            break;
        }
        case 6: {
            char f[] = "/tmp/craft-fuzz-XXXXXX", err[200];
            Oid s;
            uint32_t c;
            int fd = mkstemp(f);
            if (n >= 20) sha1(p, n - 20, (Oid *)(own + n - 20));
            if (write(fd, p, n) == (ssize_t)n) {
                D.len = 0;
                pack_index(f, err, sizeof err, &D, &s, &c);
            }
            close(fd);
            unlink(f);
            break;
        }
        case 7: { // a delta craft writes must rebuild the data; a diff must turn a into b
            halves(p, n, &A, &B);
            if (!A.p) buf_add(&A, "", 0);
            if (!B.p) buf_add(&B, "", 0);
            DeltaIndex *x = delta_index((uint8_t *)A.p, A.len);
            D.len = E.len = 0;
            if (x && delta_make(x, (uint8_t *)B.p, B.len, B.len + 64, &D))
                need(delta_apply((uint8_t *)A.p, A.len, (uint8_t *)D.p, D.len, &E) && E.len == B.len &&
                         !memcmp(E.p, B.p, B.len),
                     "delta round trip");
            if (x) delta_index_free(x);
            Lines a, b;
            Hunk *h;
            lines_split(A.p, A.len, &a);
            lines_split(B.p, B.len, &b);
            size_t k = diff_lines(&a, &b, &h), at = 0;
            E.len = 0;
            for (size_t i = 0; i < k; i++) {
                need(h[i].a0 >= at && h[i].a1 <= a.n && h[i].b1 <= b.n, "hunk range");
                for (; at < h[i].a0; at++) buf_add(&E, a.v[at].p, a.v[at].n);
                for (size_t j = h[i].b0; j < h[i].b1; j++) buf_add(&E, b.v[j].p, b.v[j].n);
                at = h[i].a1;
            }
            for (; at < a.n; at++) buf_add(&E, a.v[at].p, a.v[at].n);
            need(E.len == B.len && !memcmp(E.p, B.p, B.len), "diff round trip");
            free(h);
            free(a.v);
            free(b.v);
            break;
        }
        case 8: { // merging one change with no change gives that change, from either side
            halves(p, n, &A, &B);
            if (!A.p) buf_add(&A, "", 0);
            if (!B.p) buf_add(&B, "", 0);
            need(!merge_text(&A, &B, &A, "x", "y", 0, &E) && E.len == B.len && !memcmp(E.p, B.p, B.len),
                 "merge, ours");
            need(!merge_text(&A, &A, &B, "x", "y", 0, &E) && E.len == B.len && !memcmp(E.p, B.p, B.len),
                 "merge, theirs");
            need(!merge_text(&A, &B, &B, "x", "y", 0, &E) && E.len == B.len && !memcmp(E.p, B.p, B.len),
                 "merge, same");
            break;
        }
        }
    free(own);
    return 0;
}

#ifndef LIBFUZZER
static uint64_t rng = 88172645463325252u;

static uint32_t rnd(uint32_t n) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 20) % n;
}

int main(int argc, char **argv) { // fuzz <seconds> <seed> <file>...   each file is one starting input
    Buf in = {0}, *seeds = calloc((size_t)argc, sizeof *seeds);
    int ns = argc - 3;
    long runs = 0;
    time_t end = time(NULL) + atol(argv[1]);
    rng += strtoull(argv[2], NULL, 10) * 7919;
    for (int i = 0; i < ns; i++)
        if (!read_file(argv[i + 3], &seeds[i])) return 2;
    for (; ns && time(NULL) < end;)
        for (int k = 0; k < 200; k++, runs++) {
            Buf *s = &seeds[rnd((uint32_t)ns)];
            in.len = 0;
            buf_add(&in, s->p, s->len);
            for (uint32_t m = rnd(5); m-- && in.len > 2;) {
                size_t at = 1 + rnd((uint32_t)in.len - 1), len = 1 + rnd(12);
                static const uint8_t odd[] = {0, 1, 0x7f, 0x80, 0xff, 0x20, 0x0a, 0x2f};
                switch (rnd(6)) {
                case 0: in.p[at] ^= (char)(1 << rnd(8)); break;
                case 1: in.p[at] = (char)odd[rnd(8)]; break;
                case 2:
                    if (at + len < in.len) {
                        memmove(in.p + at, in.p + at + len, in.len - at - len);
                        in.len -= len;
                    }
                    break;
                case 3: {
                    char t[16];
                    for (size_t i = 0; i < len; i++) t[i] = (char)rnd(256);
                    buf_add(&in, t, len);
                    memmove(in.p + at + len, in.p + at, in.len - at - len);
                    memcpy(in.p + at, t, len);
                    break;
                }
                case 4: in.len = at + 1; break;
                case 5:
                    if (at + len < in.len) {
                        size_t to = 1 + rnd((uint32_t)(in.len - len));
                        memmove(in.p + to, in.p + at, len);
                    }
                    break;
                }
            }
            LLVMFuzzerTestOneInput((uint8_t *)in.p, in.len);
        }
    printf("%ld inputs, no faults\n", runs);
}
#endif
