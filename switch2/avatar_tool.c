/* SPDX-License-Identifier: ISC
 * Built-in profile avatar changer for ounce-hbmenu (Switch 2).
 * Ported from ounce-avatar-tool by 0400c3f00006e000, extended with
 * automatic center-crop, bilinear downscale/re-encode, and live preview.
 */
#include "avatar_tool.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <turbojpeg.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#define AVATAR_MAX_INPUT_BYTES        (16 * 1024 * 1024)
#define AVATAR_MAX_ENCODED_BYTES      (128 * 1024)
#define CMD_ACC_SU_GET_PROFILE_EDITOR 205
#define CMD_EDITOR_STORE_WITH_IMAGE   101

static bool hasJpegExtension(const char *name) {
    if (!name || name[0] == '.')
        return false;
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name)
        return false;
    return strcasecmp(dot, ".jpg") == 0 ||
           strcasecmp(dot, ".jpeg") == 0 ||
           strcasecmp(dot, ".jpe") == 0 ||
           strcasecmp(dot, ".jfif") == 0;
}

static int compareAvatarFile(const void *a, const void *b) {
    const AvatarFileEntry *fa = (const AvatarFileEntry *)a;
    const AvatarFileEntry *fb = (const AvatarFileEntry *)b;
    return strcasecmp(fa->name, fb->name);
}

static uint8_t *readWholeFile(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    const long len = ftell(f);
    if (len <= 0 || len > AVATAR_MAX_INPUT_BYTES) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)len);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)len, f) != (size_t)len) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_size = (size_t)len;
    return buf;
}

static int parseJpegInfo(const uint8_t *d, size_t n, int *w, int *h, int *progressive) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8)
        return -1;
    size_t i = 2;
    while (i + 4 <= n) {
        if (d[i] != 0xFF) {
            i++;
            continue;
        }
        const uint8_t marker = d[i + 1];
        if (marker == 0xFF) {
            i++;
            continue;
        }
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
            i += 2;
            continue;
        }
        const size_t seglen = ((size_t)d[i + 2] << 8) | d[i + 3];
        if (seglen < 2)
            return -1;
        if (marker >= 0xC0 && marker <= 0xCF &&
            marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
            if (i + 9 > n)
                return -1;
            *h = ((int)d[i + 5] << 8) | d[i + 6];
            *w = ((int)d[i + 7] << 8) | d[i + 8];
            *progressive = (marker == 0xC2);
            return 0;
        }
        i += 2 + seglen;
    }
    return -1;
}

/* Center-crops `src` (src_w x src_h RGB24) to a square and bilinear-scales
 * into `dst` (AVATAR_TARGET_SIZE x AVATAR_TARGET_SIZE RGB24). */
static void cropAndScaleRgb24(const uint8_t *src, int src_w, int src_h, uint8_t *dst) {
    const int side = src_w < src_h ? src_w : src_h;
    const int crop_x = (src_w - side) / 2;
    const int crop_y = (src_h - side) / 2;

    if (side == AVATAR_TARGET_SIZE) {
        for (int y = 0; y < AVATAR_TARGET_SIZE; y++) {
            const uint8_t *row = src + ((size_t)(crop_y + y) * (size_t)src_w + (size_t)crop_x) * 3;
            memcpy(dst + (size_t)y * AVATAR_TARGET_SIZE * 3, row, AVATAR_TARGET_SIZE * 3);
        }
        return;
    }

    const float scale = (float)side / (float)AVATAR_TARGET_SIZE;
    for (int y = 0; y < AVATAR_TARGET_SIZE; y++) {
        float sy = ((float)y + 0.5f) * scale - 0.5f;
        if (sy < 0.0f) sy = 0.0f;
        if (sy > (float)(side - 1)) sy = (float)(side - 1);
        const int y0 = (int)sy;
        const int y1 = (y0 + 1 < side) ? (y0 + 1) : (side - 1);
        const float fy = sy - (float)y0;
        const float iy = 1.0f - fy;

        const uint8_t *row0 = src + (size_t)(crop_y + y0) * (size_t)src_w * 3;
        const uint8_t *row1 = src + (size_t)(crop_y + y1) * (size_t)src_w * 3;
        uint8_t *out_row = dst + (size_t)y * AVATAR_TARGET_SIZE * 3;

        for (int x = 0; x < AVATAR_TARGET_SIZE; x++) {
            float sx = ((float)x + 0.5f) * scale - 0.5f;
            if (sx < 0.0f) sx = 0.0f;
            if (sx > (float)(side - 1)) sx = (float)(side - 1);
            const int x0 = (int)sx;
            const int x1 = (x0 + 1 < side) ? (x0 + 1) : (side - 1);
            const float fx = sx - (float)x0;
            const float ix = 1.0f - fx;

            const uint8_t *p00 = row0 + (size_t)(crop_x + x0) * 3;
            const uint8_t *p10 = row0 + (size_t)(crop_x + x1) * 3;
            const uint8_t *p01 = row1 + (size_t)(crop_x + x0) * 3;
            const uint8_t *p11 = row1 + (size_t)(crop_x + x1) * 3;

            const float w00 = ix * iy;
            const float w10 = fx * iy;
            const float w01 = ix * fy;
            const float w11 = fx * fy;

            for (int c = 0; c < 3; c++) {
                float v = w00 * (float)p00[c] + w10 * (float)p10[c] +
                          w01 * (float)p01[c] + w11 * (float)p11[c] + 0.5f;
                if (v < 0.0f) v = 0.0f;
                if (v > 255.0f) v = 255.0f;
                out_row[x * 3 + c] = (uint8_t)v;
            }
        }
    }
}

static bool decodeJpegBufferTo256(const uint8_t *jpg, size_t jpg_size,
                                  uint8_t out_rgb[AVATAR_RGB_BYTES],
                                  int *src_w, int *src_h, char *err, size_t err_size) {
    tjhandle dec = tjInitDecompress();
    if (!dec) {
        snprintf(err, err_size, "JPEG decoder init failed");
        return false;
    }

    int w = 0, h = 0, subsamp = 0, colorspace = 0;
    if (tjDecompressHeader3(dec, jpg, (unsigned long)jpg_size,
                            &w, &h, &subsamp, &colorspace) != 0 ||
        w <= 0 || h <= 0) {
        snprintf(err, err_size, "Invalid JPEG: %s", tjGetErrorStr2(dec));
        tjDestroy(dec);
        return false;
    }
    if (src_w) *src_w = w;
    if (src_h) *src_h = h;

    /* Pick the smallest IDCT scaling factor that keeps min(w, h) >= 256 so
     * multi-megapixel photos don't exhaust memory before cropping/scaling. */
    int dec_w = w;
    int dec_h = h;
    int num_sf = 0;
    tjscalingfactor *factors = tjGetScalingFactors(&num_sf);
    if (factors && num_sf > 0) {
        for (int i = 0; i < num_sf; i++) {
            const int sw = TJSCALED(w, factors[i]);
            const int sh = TJSCALED(h, factors[i]);
            if (sw >= AVATAR_TARGET_SIZE && sh >= AVATAR_TARGET_SIZE &&
                sw <= dec_w && sh <= dec_h) {
                dec_w = sw;
                dec_h = sh;
            }
        }
    }

    if ((size_t)dec_w > 8192 || (size_t)dec_h > 8192) {
        snprintf(err, err_size, "Image too large (%dx%d)", w, h);
        tjDestroy(dec);
        return false;
    }

    uint8_t *rgb = (uint8_t *)malloc((size_t)dec_w * (size_t)dec_h * 3);
    if (!rgb) {
        snprintf(err, err_size, "Out of memory decoding %dx%d", dec_w, dec_h);
        tjDestroy(dec);
        return false;
    }

    if (tjDecompress2(dec, jpg, (unsigned long)jpg_size, rgb,
                      dec_w, 0, dec_h, TJPF_RGB, TJFLAG_FASTDCT) != 0) {
        snprintf(err, err_size, "JPEG decode failed: %s", tjGetErrorStr2(dec));
        free(rgb);
        tjDestroy(dec);
        return false;
    }
    tjDestroy(dec);

    cropAndScaleRgb24(rgb, dec_w, dec_h, out_rgb);
    free(rgb);
    return true;
}

int avatarToolScanFiles(AvatarFileEntry *out, int max_files) {
    if (!out || max_files <= 0)
        return 0;
    DIR *dir = opendir(AVATAR_DIR_PATH);
    if (!dir)
        return 0;
    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) && count < max_files) {
        if (!hasJpegExtension(ent->d_name))
            continue;
        snprintf(out[count].name, sizeof(out[count].name), "%s", ent->d_name);
        snprintf(out[count].path, sizeof(out[count].path), "%s/%s",
                 AVATAR_DIR_PATH, ent->d_name);
        count++;
    }
    closedir(dir);
    if (count > 1)
        qsort(out, (size_t)count, sizeof(out[0]), compareAvatarFile);
    return count;
}

bool avatarToolDecodePreview(const char *jpg_path, uint8_t out_rgb[AVATAR_RGB_BYTES],
                             int *src_w, int *src_h, char *err, size_t err_size) {
    if (!jpg_path || !out_rgb) {
        snprintf(err, err_size, "Invalid preview request");
        return false;
    }
    size_t jpg_size = 0;
    uint8_t *jpg = readWholeFile(jpg_path, &jpg_size);
    if (!jpg) {
        snprintf(err, err_size, "Could not read file");
        return false;
    }
    const bool ok = decodeJpegBufferTo256(jpg, jpg_size, out_rgb, src_w, src_h, err, err_size);
    free(jpg);
    return ok;
}

#ifdef __SWITCH__
static Result getProfileEditor(AccountUid uid, Service *out) {
    return serviceDispatchIn(accountGetServiceSession(), CMD_ACC_SU_GET_PROFILE_EDITOR, uid,
        .out_num_objects = 1,
        .out_objects = out,
    );
}

static Result editorStoreWithImage(Service *editor, const AccountProfileBase *base,
                                   const AccountUserData *userdata, const void *img, size_t len) {
    return serviceDispatchIn(editor, CMD_EDITOR_STORE_WITH_IMAGE, *base,
        .buffer_attrs = {
            SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize,
            SfBufferAttr_In | SfBufferAttr_HipcMapAlias,
        },
        .buffers = {
            { userdata, sizeof(*userdata) },
            { img, len },
        },
    );
}

static void readNickname(AccountUid uid, char *out, size_t out_size) {
    AccountProfile profile;
    AccountProfileBase base;
    AccountUserData userdata;
    if (R_FAILED(accountGetProfile(&profile, uid)))
        return;
    if (R_SUCCEEDED(accountProfileGet(&profile, &userdata, &base)) && base.nickname[0])
        snprintf(out, out_size, "%s", base.nickname);
    accountProfileClose(&profile);
}
#endif

int avatarToolListUsers(AvatarUserEntry *out, int max_users,
                        char *err, size_t err_size) {
    if (!out || max_users <= 0)
        return 0;
#ifdef __SWITCH__
    Result rc = accountInitialize(AccountServiceType_Administrator);
    if (R_FAILED(rc)) {
        snprintf(err, err_size, "accountInitialize failed (0x%x)", rc);
        return -1;
    }
    AccountUid uids[ACC_USER_LIST_SIZE];
    s32 nusers = 0;
    rc = accountListAllUsers(uids, ACC_USER_LIST_SIZE, &nusers);
    if (R_FAILED(rc)) {
        accountExit();
        snprintf(err, err_size, "accountListAllUsers failed (0x%x)", rc);
        return -1;
    }
    if (nusers > max_users)
        nusers = max_users;
    for (s32 i = 0; i < nusers; i++) {
        out[i].uid[0] = uids[i].uid[0];
        out[i].uid[1] = uids[i].uid[1];
        snprintf(out[i].nickname, sizeof(out[i].nickname), "User %d", (int)i + 1);
        readNickname(uids[i], out[i].nickname, sizeof(out[i].nickname));
    }
    accountExit();
    return (int)nusers;
#else
    (void)err;
    (void)err_size;
    return 0;
#endif
}

bool avatarToolApply(const char *jpg_path, const AvatarUserEntry *user,
                     char *status, size_t status_size) {
    if (!jpg_path || !user) {
        snprintf(status, status_size, "Invalid avatar or user");
        return false;
    }
    size_t raw_size = 0;
    uint8_t *raw = readWholeFile(jpg_path, &raw_size);
    if (!raw) {
        snprintf(status, status_size, "Could not read JPEG");
        return false;
    }

    const uint8_t *upload_buf = NULL;
    size_t upload_size = 0;
    unsigned char *encoded = NULL;

    /* Fast path: already a 256x256 baseline JPEG within Switch's size limit. */
    int w = 0, h = 0, prog = 0;
    if (parseJpegInfo(raw, raw_size, &w, &h, &prog) == 0 &&
        w == AVATAR_TARGET_SIZE && h == AVATAR_TARGET_SIZE &&
        !prog && raw_size <= AVATAR_MAX_ENCODED_BYTES) {
        upload_buf = raw;
        upload_size = raw_size;
    } else {
        uint8_t *rgb256 = (uint8_t *)malloc(AVATAR_RGB_BYTES);
        if (!rgb256) {
            free(raw);
            snprintf(status, status_size, "Out of memory");
            return false;
        }
        if (!decodeJpegBufferTo256(raw, raw_size, rgb256, NULL, NULL, status, status_size)) {
            free(rgb256);
            free(raw);
            return false;
        }
        tjhandle enc = tjInitCompress();
        if (!enc) {
            free(rgb256);
            free(raw);
            snprintf(status, status_size, "JPEG encoder init failed");
            return false;
        }
        unsigned long enc_size = 0;
        int quality = 90;
        bool encoded_ok = false;
        while (quality >= 60) {
            if (encoded) {
                tjFree(encoded);
                encoded = NULL;
                enc_size = 0;
            }
            if (tjCompress2(enc, rgb256, AVATAR_TARGET_SIZE, 0, AVATAR_TARGET_SIZE,
                            TJPF_RGB, &encoded, &enc_size, TJSAMP_420, quality, 0) != 0) {
                snprintf(status, status_size, "JPEG encode failed: %s", tjGetErrorStr2(enc));
                break;
            }
            if (enc_size <= AVATAR_MAX_ENCODED_BYTES) {
                encoded_ok = true;
                break;
            }
            quality -= 15;
        }
        tjDestroy(enc);
        free(rgb256);
        if (!encoded_ok) {
            if (encoded) tjFree(encoded);
            free(raw);
            if (!status[0])
                snprintf(status, status_size, "Encoded JPEG exceeds 128 KiB");
            return false;
        }
        upload_buf = encoded;
        upload_size = (size_t)enc_size;
    }

#ifdef __SWITCH__
    Result rc = accountInitialize(AccountServiceType_Administrator);
    if (R_FAILED(rc)) {
        if (encoded) tjFree(encoded);
        free(raw);
        snprintf(status, status_size, "accountInitialize failed (0x%x)", rc);
        return false;
    }
    AccountUid uid;
    uid.uid[0] = user->uid[0];
    uid.uid[1] = user->uid[1];

    AccountProfile profile;
    AccountProfileBase base;
    AccountUserData userdata;
    Service editor;

    rc = accountGetProfile(&profile, uid);
    if (R_FAILED(rc)) {
        accountExit();
        if (encoded) tjFree(encoded);
        free(raw);
        snprintf(status, status_size, "accountGetProfile failed (0x%x)", rc);
        return false;
    }
    rc = accountProfileGet(&profile, &userdata, &base);
    accountProfileClose(&profile);
    if (R_FAILED(rc)) {
        accountExit();
        if (encoded) tjFree(encoded);
        free(raw);
        snprintf(status, status_size, "accountProfileGet failed (0x%x)", rc);
        return false;
    }
    rc = getProfileEditor(uid, &editor);
    if (R_FAILED(rc)) {
        accountExit();
        if (encoded) tjFree(encoded);
        free(raw);
        snprintf(status, status_size, "GetProfileEditor failed (0x%x)", rc);
        return false;
    }
    rc = editorStoreWithImage(&editor, &base, &userdata, upload_buf, upload_size);
    serviceClose(&editor);
    accountExit();
    if (encoded) tjFree(encoded);
    free(raw);
    if (R_FAILED(rc)) {
        snprintf(status, status_size, "StoreWithImage failed (0x%x)", rc);
        return false;
    }
    snprintf(status, status_size, "Avatar set for %s - reboot to fully apply", user->nickname);
    return true;
#else
    (void)upload_buf;
    (void)upload_size;
    if (encoded) tjFree(encoded);
    free(raw);
    snprintf(status, status_size, "Only available on Switch 2");
    return false;
#endif
}
