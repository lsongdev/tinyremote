#pragma once
#include <stddef.h>

/* Load a URL path from the embedded resource manifest. Returns HTTP status
 * (200/403/404/500); on success the caller owns a NUL-terminated buffer. */
int tr_web_asset_load(const char *path, char **out, size_t *len);
