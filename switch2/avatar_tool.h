/* SPDX-License-Identifier: ISC
 * Built-in profile avatar changer for ounce-hbmenu (Switch 2).
 * Ported from ounce-avatar-tool by 0400c3f00006e000, extended with
 * automatic center-crop, bilinear downscale/re-encode, and live preview.
 */
#ifndef HBMENU_AVATAR_TOOL_H
#define HBMENU_AVATAR_TOOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AVATAR_DIR_PATH     "sdmc:/avatars"
#define AVATAR_MAX_FILES    128
#define AVATAR_MAX_USERS    8
#define AVATAR_TARGET_SIZE  256
#define AVATAR_RGB_BYTES    (AVATAR_TARGET_SIZE * AVATAR_TARGET_SIZE * 3)

typedef struct {
    char name[256];
    char path[512];
} AvatarFileEntry;

typedef struct {
    uint64_t uid[2];
    char nickname[64];
} AvatarUserEntry;

/* Scans sdmc:/avatars for .jpg / .jpeg files (sorted alphabetically).
 * Returns the number of entries written (0 if missing or empty). */
int avatarToolScanFiles(AvatarFileEntry *out, int max_files);

/* Lists all console user profiles via acc:su.
 * Returns the number of users written, or -1 on error (with message in err). */
int avatarToolListUsers(AvatarUserEntry *out, int max_users,
                        char *err, size_t err_size);

/* Decodes any JPEG (any size, baseline or progressive), center-crops to a
 * square, and scales to 256x256 RGB24 into `out_rgb` for preview or encode.
 * Writes the original image dimensions into `src_w` / `src_h` when non-NULL.
 * Returns true on success, false on error (with reason in err). */
bool avatarToolDecodePreview(const char *jpg_path, uint8_t out_rgb[AVATAR_RGB_BYTES],
                             int *src_w, int *src_h, char *err, size_t err_size);

/* Applies `jpg_path` as the profile icon for `user`.
 * Automatically center-crops, downscales to 256x256, and re-encodes as a
 * baseline JPEG if needed. Returns true on success, false on failure. */
bool avatarToolApply(const char *jpg_path, const AvatarUserEntry *user,
                     char *status, size_t status_size);

#endif
