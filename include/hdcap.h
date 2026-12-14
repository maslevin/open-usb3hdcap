/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Matt Slevinsky */
/*
 * open-usb3hdcap: user-space driver core for the StarTech USB3HDCAP (YUAN UB-530, USB 1164:F533).
 *
 * Written from the observed protocol in docs/PROTOCOL.md (clean-room: no vendor code).
 */
#ifndef HDCAP_H
#define HDCAP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HDCAP_VID 0x1164
#define HDCAP_PID 0xF533

/* Vendor requests (see docs/PROTOCOL.md) */
#define HDCAP_REQ_I2C   0xC0 /* wValue = 8-bit I2C address, wIndex = register, 1 data byte */
#define HDCAP_REQ_GPIO  0xC1 /* wValue = (op << 8) | pin */

/* I2C addresses (8-bit) of the chips behind the FX3 */
#define HDCAP_I2C_MST3367 0x9C /* HDMI receiver + VGA/Component ADC */
#define HDCAP_I2C_TW9900  0x88 /* composite/S-Video decoder */
#define HDCAP_I2C_CS53L21 0x94 /* stereo audio ADC */
#define HDCAP_I2C_CPLD    0x98 /* board glue logic (Altera MAX II) */

typedef struct hdcap hdcap;

/* Error codes: negative values are libusb errors passed through; these are ours. */
#define HDCAP_ERR_NOT_FOUND  (-1000)
#define HDCAP_ERR_PARSE      (-1001)
#define HDCAP_ERR_NOMEM      (-1002)

/* Open the first attached USB3HDCAP and claim its interfaces. */
int  hdcap_open(hdcap **out);
void hdcap_close(hdcap *dev);
const char *hdcap_strerror(int err);

/* USB link speed in Mbit/s (5000 for SuperSpeed, 480 for High Speed). Video above ~24 MB/s
 * (HDMI, VGA, Component progressive) needs SuperSpeed. */
int hdcap_link_speed_mbps(const hdcap *dev);

/* Low-level control */
int hdcap_vendor_out(hdcap *dev, uint8_t req, uint16_t value, uint16_t index);
int hdcap_i2c_write(hdcap *dev, uint8_t addr, uint8_t reg, uint8_t val);
int hdcap_i2c_read(hdcap *dev, uint8_t addr, uint8_t reg, uint8_t *val);
int hdcap_set_alt(hdcap *dev, int iface, int alt);

/*
 * Run a sequence file (format: sequences/README.md). Returns 0 or a negative error.
 * If verbose is non-zero, each operation is printed to stderr.
 */
int hdcap_run_sequence(hdcap *dev, const char *path, int verbose);
/* Same, but every `delay` is capped at max_delay_ms (negative = no cap). */
int hdcap_run_sequence_ex(hdcap *dev, const char *path, int verbose, int max_delay_ms);

/* ---------- Inputs and signal ---------- */

typedef enum {
    HDCAP_INPUT_HDMI,       /* HDMI / DVI-D (MST3367 digital) */
    HDCAP_INPUT_VGA,        /* VGA / DVI-A RGB (MST3367 ADC) */
    HDCAP_INPUT_COMPONENT,  /* YPbPr (MST3367 ADC) */
    HDCAP_INPUT_COMPOSITE,  /* CVBS (TW9900) */
    HDCAP_INPUT_SVIDEO,     /* Y/C (TW9900) */
    HDCAP_INPUT_DVI         /* DVI-D on the DVI-I connector (MST3367 second TMDS port) */
} hdcap_input;
#define HDCAP_INPUT_COUNT 6

typedef struct {
    int         locked;      /* stable signal present */
    int         interlaced;
    int         vtotal;      /* lines per frame (per field for interlaced MST3367 sources) */
    double      hfreq_hz;
    double      vfreq_hz;    /* frame (or field) rate */
    int         htotal;      /* HDMI/DVI: pixels per line incl. blanking, else 0 */
    int         hactive;     /* HDMI/DVI: active pixels per line, else 0 */
    const char *standard;    /* analog SD standard (TW9900 inputs), else NULL */
    uint8_t     raw[8];      /* status registers, for debugging */
} hdcap_signal;

const char *hdcap_input_name(hdcap_input in);
/* One-time device init after open: fixed requests and capability probes. */
int hdcap_init(hdcap *dev);
/* Reset the front end and configure every chip for the given input (blocks for ~0.3-3 s). */
int hdcap_select_input(hdcap *dev, hdcap_input in);
/* Read the current signal state for the selected input. */
int hdcap_get_signal(hdcap *dev, hdcap_input in, hdcap_signal *s);
/* Poll until a stable signal is seen (returns 1), the timeout passes (0), or an error (<0). */
int hdcap_wait_signal(hdcap *dev, hdcap_input in, int timeout_ms, hdcap_signal *s);

/* ---------- Digital inputs (HDMI / DVI): colour format and audio source ---------- */

typedef struct {
    int valid;          /* an AVI InfoFrame was received */
    int colorspace;     /* 0 RGB, 1 YCbCr 4:2:2, 2 YCbCr 4:4:4 */
    int colorimetry;    /* 0 none, 1 BT.601, 2 BT.709, 3 extended */
    int quant_range;    /* RGB: 0 default, 1 limited, 2 full */
    int vic;            /* CEA-861 video identification code (0 = none / IT format) */
    uint8_t pb[4];      /* raw PB1..PB4 */
} hdcap_avi;

typedef struct {
    hdcap_avi avi;
    int  full_range;     /* RGB input treated as 0-255 */
    int  bt709;          /* matrix uses BT.709 (else BT.601) */
    int  ycbcr_passthru; /* source already sends YCbCr */
    int  embedded_audio; /* audio from the HDMI stream (else line-in) */
} hdcap_digital_setup;

/* Read the AVI InfoFrame captured by the MST3367 (bank 2, 0x48-0x4B). */
int hdcap_read_avi(hdcap *dev, hdcap_avi *avi);
/* After lock on HDMI/DVI: wait up to timeout_ms for the AVI InfoFrame, then program the colour
 * matrix for the source's format and select embedded or line-in audio. */
int hdcap_setup_digital(hdcap *dev, int timeout_ms, hdcap_digital_setup *out);

/* ---------- SD inputs (Composite / S-Video): TV standard ---------- */

/* TW9900 standards (SDT register values). HDCAP_STD_AUTO restarts automatic detection. */
typedef enum {
    HDCAP_STD_NTSC_M = 0, HDCAP_STD_PAL = 1, HDCAP_STD_SECAM = 2, HDCAP_STD_NTSC_443 = 3,
    HDCAP_STD_PAL_M = 4, HDCAP_STD_PAL_CN = 5, HDCAP_STD_PAL_60 = 6, HDCAP_STD_AUTO = 7
} hdcap_std;

const char *hdcap_std_name(hdcap_std std);
/* After lock on Composite/S-Video: force a standard, or (AUTO) restart detection and wait up to
 * timeout_ms for it to finish. Returns the standard in use (>= 0) or a negative error. */
int hdcap_setup_sd(hdcap *dev, hdcap_std std, int timeout_ms);

/* Composite/S-Video picture adjustment (TW9900 0x10-0x15, datasheet units). Defaults are the
 * Windows driver's values. */
typedef struct {
    int brightness;   /* -128..127 (offset) */
    int contrast;     /* 0..255 percent */
    int saturation;   /* 0..255, 128 = 100% (U and V gain) */
    int hue;          /* -128..127, 0.28 degrees per step; NTSC only */
    int sharpness;    /* 0..15 */
} hdcap_picture;
#define HDCAP_PICTURE_DEFAULTS { -9, 121, 128, 0, 2 }
int hdcap_set_picture(hdcap *dev, const hdcap_picture *p);

/* ---------- Analog timing modes (VGA / Component) ---------- */

typedef struct {
    const char *name;
    int    htotal, hactive, hstart;   /* samples per line; hstart = sync + back porch */
    int    vtotal, vactive, vstart;   /* lines per frame; vactive/vstart per field if interlaced */
    double pclk_mhz;
    int    interlaced;
    int    family;                    /* 0 = VESA/PC, 1 = CEA-861 video */
    int    clamp_delay;               /* ADC clamp placement override (clocks after HSYNC ends); 0 = by pixel clock */
} hdcap_mode;

const hdcap_mode *hdcap_modes(size_t *count);
/* Best standard mode for a locked analog signal, or NULL. */
const hdcap_mode *hdcap_find_mode(hdcap_input in, const hdcap_signal *s);
/* True for progressive sources with at most ~320 lines per frame (240p/288p) on the analog inputs
 * (Composite, S-Video, VGA, Component): their frames are line-doubled so they keep a 4:3 shape. */
int hdcap_wants_line_double(hdcap_input in, const hdcap_signal *s);
/* Program the MST3367 for an analog mode on VGA or Component: the ADC front end for the mode's
 * pixel clock (PLL gain, clamp timing, sync width), the sampling PLL (h-total), and the crop window
 * on the active area shifted by the given offsets (samples / lines). */
int hdcap_set_mode(hdcap *dev, hdcap_input in, const hdcap_mode *m, int hoffset, int voffset);

/* ADC sampling phase (VGA/Component): 0..63 across one sample period. hdcap_auto_phase() measures
 * the MST3367's sharpness meter at HDCAP_PHASE_STEPS phases, then at HDCAP_PHASE_FINE phases around
 * the best (about 50 ms each, so about 1.25 s in all), and sets the sharpest. When the picture has
 * too little detail to tell phases apart (the spread between best and worst is under
 * HDCAP_PHASE_MIN_SPREAD tenths of a percent) it sets phase 0 and reports found = 0. Call it after
 * hdcap_set_mode(), with the source showing a picture. */
#define HDCAP_PHASE_STEPS      16
#define HDCAP_PHASE_FINE       7   /* then every phase from the coarse peak - 3 to + 3 */
#define HDCAP_PHASE_MIN_SPREAD 10
/* After the coarse pass the first phase is measured again; if the reading moved by more than
 * HDCAP_PHASE_MAX_DRIFT tenths of a percent the picture changed during the sweep (e.g. a screen
 * still being drawn), its peak is not trusted: found = 0, unsteady = 1. A steady picture repeats
 * within about 0.3 %. */
#define HDCAP_PHASE_MAX_DRIFT  20
typedef struct {
    int      phase;                          /* the phase set */
    int      found;                          /* 1 = a sharpness peak was found */
    int      coarse_phase;                   /* the coarse pass's peak */
    uint32_t best, worst;                    /* meter range over the coarse pass */
    uint32_t value[HDCAP_PHASE_STEPS];       /* meter at phase i * 64 / HDCAP_PHASE_STEPS */
    uint32_t fine[HDCAP_PHASE_FINE];         /* meter at coarse_phase - 3 + i (when found); for a
                                              * check: at phase - span, phase + span, phase */
    int      check_ok;                       /* check: no neighbour beats the phase (it is a peak) */
    uint32_t repeat;                         /* meter at value[0]'s phase, measured again after the pass */
    int      unsteady;                       /* the picture changed during the sweep: no result */
} hdcap_phase_result;
int hdcap_auto_phase(hdcap *dev, hdcap_phase_result *res);
/* The decision part of hdcap_auto_phase(): from res->value, fill in phase, found, best, worst. */
void hdcap_phase_choose(hdcap_phase_result *res);
/* The same sweep without blocking, for use while streaming: start it, then call poll with the
 * current time (any clock in ns) from the streaming loop. Poll returns 0 while measuring, 1 when
 * done (sw->res filled in and the phase set), or a negative error; the meter registers are
 * restored either way. While it runs the picture's sampling phase steps through all values. */
typedef struct {
    hdcap_phase_result res;
    int      active, step, check;   /* check: 0 sweep, 1 neighbour check, 2 level reading */
    uint8_t  s1e, s1f;
    uint64_t due_ns;
} hdcap_phase_sweep;
int hdcap_phase_sweep_start(hdcap *dev, hdcap_phase_sweep *sw, uint64_t now_ns);
int hdcap_phase_sweep_poll(hdcap *dev, hdcap_phase_sweep *sw, uint64_t now_ns);
/* A quick check that a phase is still the sharpest, polled the same way: measures phase - span and
 * phase + span, then phase itself, and leaves the phase set. res.check_ok = 0 when a neighbour reads
 * more than HDCAP_PHASE_CHECK_MARGIN tenths of a percent sharper: the phase is off its peak (for
 * example it was measured while the source showed a boot screen) and a full sweep is due. */
#define HDCAP_PHASE_CHECK_STEPS  3
#define HDCAP_PHASE_CHECK_SPAN   4
#define HDCAP_PHASE_CHECK_MARGIN 5
int hdcap_phase_check_start(hdcap *dev, hdcap_phase_sweep *sw, int phase, uint64_t now_ns);
/* A level reading, polled the same way: one meter measurement at the phase in use (res.fine[2]),
 * without changing it. It does not disturb the picture (verified: no frame changed while the meter
 * ran and while 0x1E/0x1F were cleared), so frames need not be held. Tells how much detail the
 * picture has now, compared with the picture a phase was found on. */
int hdcap_phase_level_start(hdcap *dev, hdcap_phase_sweep *sw, int phase, uint64_t now_ns);
/* Stop a sweep or check early (e.g. the stream is stopping): restores the meter registers and
 * leaves the phase wherever it was. */
int hdcap_phase_sweep_abort(hdcap *dev, hdcap_phase_sweep *sw);
int hdcap_set_phase(hdcap *dev, int phase);

/* ADC front-end settings the driver uses for a pixel clock (exposed for tests and tools). */
typedef struct {
    uint8_t pll_gain;      /* bank 0 0x03 */
    uint8_t clamp_delay;   /* 0x05 */
    uint8_t clamp_width;   /* 0x06 */
    uint8_t hsync_width;   /* 0x07; 0 = leave the input table's value */
    int     clamp_level;   /* 0x39 for component (clamp_delay + clamp_width - 0x78); -1 = leave */
} hdcap_frontend;
hdcap_frontend hdcap_frontend_for(hdcap_input in, double pclk_mhz);

/* ---------- Stream demultiplexing ---------- */

typedef struct {
    int      width;        /* pixels per line (bytes / 2) */
    int      height;       /* lines in the delivered frame */
    int      interlaced;   /* 1 if woven from two fields */
    uint64_t index;        /* frame counter */
    const uint8_t *yuyv;   /* width * height * 2 bytes, packed YUYV */
} hdcap_frame;

typedef void (*hdcap_frame_cb)(const hdcap_frame *frame, void *user);
/* samples: interleaved int16 L,R; count = number of stereo frames. 48 kHz. */
typedef void (*hdcap_audio_cb)(const int16_t *samples, size_t count, void *user);

typedef struct hdcap_demux hdcap_demux;

hdcap_demux *hdcap_demux_new(hdcap_frame_cb on_frame, hdcap_audio_cb on_audio, void *user);
void hdcap_demux_free(hdcap_demux *dx);
/* Progressive SD sources (240p/288p consoles on Composite/S-Video, 15 kHz RGB on VGA, 240p on
 * Component): emit every field as its own frame with each line doubled, instead of weaving field
 * pairs. The width is the capture window's; the height is twice the field's active lines:
 * 720x480/576 from the TW9900 and from the MST3367's 15 kHz modes, other sizes when a different
 * window is in use (e.g. 720x496 with the default VGA window and no 15 kHz mode). The height
 * holds through a few odd fields and follows a new field size once it has held for 30 fields
 * (0.5 s at 60 Hz, 0.6 s at 50 Hz). */
void hdcap_demux_set_line_double(hdcap_demux *dx, int on);
/* Feed raw isochronous payload bytes (any chunking). */
void hdcap_demux_feed(hdcap_demux *dx, const uint8_t *data, size_t len);

typedef struct {
    uint64_t bytes, video_lines, audio_records, audio_frames, frames, resyncs, dropped_frames;
    int last_line_bytes;
} hdcap_demux_stats;
void hdcap_demux_get_stats(const hdcap_demux *dx, hdcap_demux_stats *st);

/* ---------- Streaming ---------- */

/* Start isochronous streaming. Selects IF0 alt 1 on SuperSpeed (16 KiB per 125 us) or alt 2 on
 * High Speed (3 KiB per 125 us, the most USB 2.0 allows). Payload is fed to the given demuxer. */
int  hdcap_stream_start(hdcap *dev, hdcap_demux *dx);
/* Same, choosing the alt setting for an expected stream rate in bytes/s (0 = unknown -> largest).
 * SuperSpeed: alt 1 carries ~131 MB/s, alt 2 ~262 MB/s. High Speed: alt 2 (~24.6 MB/s). */
int  hdcap_stream_start_rate(hdcap *dev, hdcap_demux *dx, double bytes_per_sec);
/* Expected stream rate for a locked signal: every line (blanking included) is sent at the active
 * width, so rate = line rate x (2 x active width + header) plus audio. 0 if the width is unknown. */
double hdcap_estimate_rate(hdcap_input in, const hdcap_signal *s, const hdcap_mode *analog_mode);
/* Pump USB events; call repeatedly. timeout_ms <= 0 means non-blocking. Returns < 0 once the
 * stream has failed for good (device unplugged, transfers refused): stop and reopen. */
int  hdcap_stream_poll(hdcap *dev, int timeout_ms);
void hdcap_stream_stop(hdcap *dev);

typedef struct {
    uint64_t transfers, packets, empty_packets, error_packets, bytes;
} hdcap_stream_stats;
void hdcap_stream_get_stats(const hdcap *dev, hdcap_stream_stats *st);

/* ---------- Session: the complete capture loop on a worker thread ---------- */

typedef struct hdcap_session hdcap_session;

typedef struct {
    hdcap_input input;
    int         analog_mode;   /* VGA/Component: -1 = auto, else index into hdcap_modes() */
    int         h_offset, v_offset;
    hdcap_std   tv_standard;   /* Composite/S-Video */
    int           picture_set; /* 0 = HDCAP_PICTURE_DEFAULTS */
    hdcap_picture picture;     /* Composite/S-Video; changing only this applies without restarting */
} hdcap_session_config;

typedef enum {
    HDCAP_SESSION_STARTING, HDCAP_SESSION_NO_DEVICE, HDCAP_SESSION_NO_SIGNAL,
    HDCAP_SESSION_STREAMING, HDCAP_SESSION_ERROR, HDCAP_SESSION_STOPPED
} hdcap_session_state;

typedef struct {
    hdcap_session_state state;
    hdcap_input  input;
    hdcap_signal signal;
    int          width, height, interlaced;  /* of delivered frames (0 until streaming) */
    double       fps;                        /* measured over the last second */
    int          link_mbps;
    char         detail[160];                /* human-readable: mode / standard / error */
    int          hdcp_blocked;               /* HDCP-protected source: notice shown, audio muted */
} hdcap_session_status;

enum { HDCAP_LOG_DEBUG, HDCAP_LOG_INFO, HDCAP_LOG_WARNING, HDCAP_LOG_ERROR };

typedef struct {
    /* All callbacks run on the session's worker thread. now_ns = hdcap_now_ns() at delivery. */
    void (*on_frame)(const hdcap_frame *frame, uint64_t now_ns, void *user);
    void (*on_audio)(const int16_t *samples, size_t count, uint64_t now_ns, void *user);
    void (*on_status)(const hdcap_session_status *status, void *user);   /* on changes, and once a second */
    void (*log)(int level, const char *message, void *user);
    void *user;
} hdcap_session_callbacks;

hdcap_session *hdcap_session_start(const hdcap_session_config *cfg, const hdcap_session_callbacks *cb);
/* Apply a new configuration: the session restarts its loop with it. */
void hdcap_session_set_config(hdcap_session *s, const hdcap_session_config *cfg);
void hdcap_session_get_config(hdcap_session *s, hdcap_session_config *cfg);
void hdcap_session_get_status(hdcap_session *s, hdcap_session_status *st);
void hdcap_session_stop(hdcap_session *s);
const char *hdcap_session_state_name(hdcap_session_state st);
/* Monotonic clock in nanoseconds (the timebase of the session callbacks). */
uint64_t hdcap_now_ns(void);

/* ---------- Audio clock conversion ---------- */

/* Drift-correcting resampler for the card's 48 kHz stereo int16 audio. The card's clock is not
 * the host's (typically some hundred ppm apart). Feed input frames with their arrival time on
 * the host clock; output is exactly 48 kHz on the host clock, stamped on a continuous timeline
 * (*out_ts_ns = host time of the first output frame). Output per call is about `frames`
 * (size out_cap at frames + 16). Not thread-safe; one instance per stream. */
typedef struct hdcap_resampler hdcap_resampler;
typedef struct {
    double card_rate_hz;   /* measured input rate */
    double ratio_ppm;      /* current input step vs nominal */
    double error_ms;       /* filtered timeline error vs capture time */
    uint64_t resets;       /* timeline resets (gaps, restarts) */
} hdcap_resampler_stats;

hdcap_resampler *hdcap_resampler_new(void);
void hdcap_resampler_free(hdcap_resampler *r);
void hdcap_resampler_reset(hdcap_resampler *r);
size_t hdcap_resampler_process(hdcap_resampler *r, const int16_t *in, size_t frames, uint64_t now_ns,
                               int16_t *out, size_t out_cap, uint64_t *out_ts_ns);
void hdcap_resampler_get_stats(const hdcap_resampler *r, hdcap_resampler_stats *st);

/* ---------- HDCP compliance ---------- */

/* A capture device is an unprotected output: while an HDMI/DVI source has HDCP active, its picture
 * and sound must not be delivered. hdcap_hdcp_status() returns 1 if the receiver reports HDCP
 * active, 0 if not, < 0 on error; raw (optional) gets bank 1 registers 0x01 and 0x34.
 * hdcap_render_hdcp_notice() fills a YUYV frame with the "HDCP-protected source / capture blocked"
 * notice. hdcap_session applies both automatically. */
int  hdcap_hdcp_status(hdcap *dev, uint8_t raw[2]);
void hdcap_render_hdcp_notice(uint8_t *yuyv, int width, int height);

/* ---------- Deinterlacing ---------- */

/* Turns each woven interlaced frame (as delivered with hdcap_frame.interlaced: field 0 on even lines,
 * captured first) into two progressive frames, one per field, at the full field rate. ADAPTIVE keeps
 * still detail and interpolates motion, using past fields only (no added latency); BOB always
 * interpolates. One instance per stream; reset it after a discontinuity. */
typedef enum { HDCAP_DEINT_OFF = 0, HDCAP_DEINT_BOB = 1, HDCAP_DEINT_ADAPTIVE = 2 } hdcap_deint_mode;
typedef struct hdcap_deinterlacer hdcap_deinterlacer;
hdcap_deinterlacer *hdcap_deint_new(void);
void hdcap_deint_free(hdcap_deinterlacer *d);
void hdcap_deint_reset(hdcap_deinterlacer *d);
/* woven: packed YUYV rows of `stride` bytes. out0 (field 0, earlier) and out1 (field 1) receive
 * width x height YUYV rows of out_stride bytes. Returns 2, or -1 on allocation failure. */
int hdcap_deint_process(hdcap_deinterlacer *d, hdcap_deint_mode mode, const uint8_t *woven, int stride, int width,
                        int height, uint8_t *out0, uint8_t *out1, int out_stride);

/* ---------- Helpers ---------- */

/* Convert packed YUYV (BT.601 limited range) to RGB24. */
void hdcap_yuyv_to_rgb24(const uint8_t *yuyv, uint8_t *rgb, int width, int height);

#ifdef __cplusplus
}
#endif
#endif
