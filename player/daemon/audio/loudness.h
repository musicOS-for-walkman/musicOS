/* audio/loudness.h - lazy EBU R128 measurement and storage.
 *
 * The player measures a track only when it is about to be played (the audio
 * start requests the current path; the app also requests the queued next
 * path).  Results live in /opt3/musicOS/data/loudness.db keyed by absolute path +
 * source version (mtime sec+nsec + size), so a replaced file - even in the
 * same second - is measured again.  The worker decodes on a background thread
 * and calls the ready callback with the integrated LUFS.
 */
#ifndef PLAYER_AUDIO_LOUDNESS_H
#define PLAYER_AUDIO_LOUDNESS_H

typedef void (*LoudnessReadyCb)(const char *path, double lufs);

void loudness_init(void);
void loudness_shutdown(void);
void loudness_set_ready_cb(LoudnessReadyCb cb);

/* Schedule a measurement if there is no fresh DB entry.  Safe from any
 * thread; duplicate requests are dropped.  Returns 0 when queued/already
 * known, -1 on invalid input. */
int loudness_request(const char *path);

/* Read a fresh DB entry without decoding.  Returns 0 on success. */
int loudness_lookup(const char *path, double *lufs);

/* Number of decode+measure passes since startup.  Diagnostics/tests: used to
 * prove that in-flight dedup prevents duplicate measurement (AUD-04). */
long loudness_measure_count(void);

#endif /* PLAYER_AUDIO_LOUDNESS_H */
