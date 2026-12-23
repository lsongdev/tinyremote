#include "tr_web_assets.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

typedef struct {
    const char *name;
    const unsigned char *bytes;
    size_t compressed_len;
    size_t raw_len;
} tr_web_asset_t;

#include "tr_web_assets.generated.inc"

int tr_web_asset_load(const char *path, char **out, size_t *len) {
    if (!out || !len) return 500;
    *out = NULL;
    *len = 0;
    if (!path) return 404;
    if (strstr(path, "..") || strchr(path, '\\')) return 403;
    while (*path == '/') path++;
    if (!*path) path = "index.html";
    for (size_t i = 0; i < sizeof(web_assets) / sizeof(web_assets[0]); i++) {
        const tr_web_asset_t *asset = &web_assets[i];
        if (strcmp(path, asset->name) != 0) continue;
        char *data = malloc(asset->raw_len + 1);
        if (!data) return 500;
        /* Even an empty asset needs a nonzero output capacity for zlib. */
        uLongf size = (uLongf)asset->raw_len + 1;
        int rc = uncompress((unsigned char *)data, &size, asset->bytes,
                            (uLong)asset->compressed_len);
        if (rc != Z_OK || size != asset->raw_len) {
            free(data);
            return 500;
        }
        data[size] = '\0';
        *out = data;
        *len = (size_t)size;
        return 200;
    }
    return 404;
}
