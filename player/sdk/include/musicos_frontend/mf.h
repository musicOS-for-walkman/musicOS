/* mf.h - the single entry point of the musicOS frontend SDK (ADR-0100 D4).
 *
 * Link libmusicos_frontend.a and libmusicos_wire.a; include this header and
 * nothing else from the project.  The SDK is pure C99 + POSIX and contains no
 * LVGL, EGL/GLES2, SDL, FreeType, FFmpeg, SQLite or daemon-private header.
 *
 * Minimal event-driven frontend:
 *
 *     MfConfig cfg = {0};
 *     cfg.client_name = "my-frontend";
 *     cfg.role = MF_ROLE_PRIMARY;
 *     mf_default_sock_path(path, sizeof path);
 *     cfg.transport = mf_transport_unix(path);
 *     cfg.on_event = on_event;
 *     MfErrorInfo err;
 *     MfClient *mf = mf_open(&cfg, &err);
 *     for (;;) {
 *         poll(fds, 1, 16);            // fds[0].fd = mf_poll_fd(mf)
 *         mf_tick(mf);                 // typed events + view updates
 *         render(mf_view(mf));         // pure memory read
 *     }
 */
#ifndef MUSICOS_FRONTEND_MF_H
#define MUSICOS_FRONTEND_MF_H

#include "musicos_frontend/mf_types.h"
#include "musicos_frontend/mf_events.h"
#include "musicos_frontend/mf_view.h"
#include "musicos_frontend/mf_client.h"
#include "musicos_frontend/mf_library.h"
#include "musicos_frontend/mf_commands.h"
#include "musicos_frontend/mf_media_io.h"
#include "musicos_frontend/mf_prefs.h"
#include "musicos_frontend/mf_dsp.h"

#endif /* MUSICOS_FRONTEND_MF_H */
