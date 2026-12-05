/* SPDX-License-Identifier: ISC
 * PS4-style theme sound pack: installs a sound-pack zip from the SD card
 * into the theme pack folder and feeds its UI cues to the SFX engine.
 * Falls back to built-in synth sounds.
 */
#ifndef HBMENU_SFX_PACK_H
#define HBMENU_SFX_PACK_H

#include <stddef.h>

/* true when themes/ps4-orbis/sounds/cursor_move.wav exists on the SD card */
int sfxPackInstalled(void);

/* true when the zip contains a theme.cfg (i.e. it is a mountable theme,
 * not a sound pack). */
int sfxPackZipLooksLikeTheme(const char *zip_path);

/* Extract a local theme-pack zip (sound cues + theme.json) into
 * themes/ps4-orbis/. Returns the number of extracted cue files, or -1
 * with err filled when the zip holds nothing usable. The zip is left in
 * place; the caller removes it on success. */
int sfxPackInstallZip(const char *zip_path, char *err, size_t err_size);

/* Load installed pack wav files into the SFX engine (safe if absent). */
void sfxPackLoadActive(void);

#endif
