// tree.c — Tree object serialization and construction
#include "tree.h"
#include "index.h"
#include "pes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

// Forward declaration from object.c
int object_write(ObjectType type, const void *data, size_t len, ObjectID *id_out);

// ─── Mode Constants ─────────────────────────────────────────────────────────

#define MODE_FILE      0100644
#define MODE_EXEC      0100755
#define MODE_DIR       0040000

// ─── PROVIDED ───────────────────────────────────────────────────────────────

uint32_t get_file_mode(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    if (S_ISDIR(st.st_mode))  return MODE_DIR;
    if (st.st_mode & S_IXUSR) return MODE_EXEC;
    return MODE_FILE;
}

int tree_parse(const void *data, size_t len, Tree *tree_out) {
    tree_out->count = 0;
    const uint8_t *ptr = (const uint8_t *)data;
    const uint8_t *end = ptr + len;

    while (ptr < end && tree_out->count < MAX_TREE_ENTRIES) {
        TreeEntry *entry = &tree_out->entries[tree_out->count];
        const uint8_t *space = memchr(ptr, ' ', end - ptr);
        if (!space) return -1;
        char mode_str[16] = {0};
        size_t mode_len = space - ptr;
        if (mode_len >= sizeof(mode_str)) return -1;
        memcpy(mode_str, ptr, mode_len);
        entry->mode = strtol(mode_str, NULL, 8);
        ptr = space + 1;
        const uint8_t *null_byte = memchr(ptr, '\0', end - ptr);
        if (!null_byte) return -1;
        size_t name_len = null_byte - ptr;
        if (name_len >= sizeof(entry->name)) return -1;
        memcpy(entry->name, ptr, name_len);
        entry->name[name_len] = '\0';
        ptr = null_byte + 1;
        if (ptr + HASH_SIZE > end) return -1; 
        memcpy(entry->hash.hash, ptr, HASH_SIZE);
        ptr += HASH_SIZE;
        tree_out->count++;
    }
    return 0;
}

static int compare_tree_entries(const void *a, const void *b) {
    return strcmp(((const TreeEntry *)a)->name, ((const TreeEntry *)b)->name);
}

int tree_serialize(const Tree *tree, void **data_out, size_t *len_out) {
    size_t max_size = tree->count * 296; 
    uint8_t *buffer = malloc(max_size);
    if (!buffer) return -1;
    Tree sorted_tree = *tree;
    qsort(sorted_tree.entries, sorted_tree.count, sizeof(TreeEntry), compare_tree_entries);
    size_t offset = 0;
    for (int i = 0; i < sorted_tree.count; i++) {
        const TreeEntry *entry = &sorted_tree.entries[i];
        int written = sprintf((char *)buffer + offset, "%o %s", entry->mode, entry->name);
        offset += written + 1;
        memcpy(buffer + offset, entry->hash.hash, HASH_SIZE);
        offset += HASH_SIZE;
    }
    *data_out = buffer;
    *len_out = offset;
    return 0;
}

// ─── TODO: Implement these ──────────────────────────────────────────────────

static int write_tree_recursive(IndexEntry *entries, int count, int depth, ObjectID *id_out) {
    Tree tree;
    tree.count = 0;

    for (int i = 0; i < count; i++) {
        char *path = entries[i].path;
        // Skip parts of the path we have already processed
        for(int d = 0; d < depth; d++) {
            path = strchr(path, '/');
            if (path) path++;
        }
        if (!path) continue;

        char *slash = strchr(path, '/');
        if (slash) {
            // It's a subdirectory
            int name_len = slash - path;
            char dirname[512];
            strncpy(dirname, path, name_len);
            dirname[name_len] = '\0';

            // Check if this directory is already in the tree
            int exists = 0;
            for (int k = 0; k < tree.count; k++) {
                if (strcmp(tree.entries[k].name, dirname) == 0) {
                    exists = 1;
                    break;
                }
            }
            if (exists) continue;

            // Find all entries that start with this directory
            int sub_count = 0;
            while (i + sub_count < count) {
                char *sub_path = entries[i + sub_count].path;
                for(int d = 0; d < depth; d++) {
                    sub_path = strchr(sub_path, '/');
                    if (sub_path) sub_path++;
                }
                if (sub_path && strncmp(sub_path, dirname, name_len) == 0 && sub_path[name_len] == '/') {
                    sub_count++;
                } else {
                    break;
                }
            }

            ObjectID sub_hash;
            if (write_tree_recursive(&entries[i], sub_count, depth + 1, &sub_hash) != 0)
                return -1;

            TreeEntry *new_entry = &tree.entries[tree.count++];
            new_entry->mode = MODE_DIR;
            strcpy(new_entry->name, dirname);
            new_entry->hash = sub_hash;

            i += sub_count - 1; // Skip ahead
        } else {
            // It's a file
            TreeEntry *new_entry = &tree.entries[tree.count++];
            new_entry->mode = entries[i].mode;
            strcpy(new_entry->name, path);
            new_entry->hash = entries[i].hash;
        }
    }

    void *data;
    size_t len;
    if (tree_serialize(&tree, &data, &len) != 0) return -1;
    if (object_write(OBJ_TREE, data, len, id_out) != 0) {
        free(data);
        return -1;
    }
    free(data);
    return 0;
}

int tree_from_index(ObjectID *id_out) {
    Index index;
    if (index_load(&index) != 0) return -1;
    if (index.count == 0) return -1;

    return write_tree_recursive(index.entries, index.count, 0, id_out);
}