// UI-thread file exchange ABI. All returned strings remain valid until the
// next call. A null poll is the fast path, including when the window is idle.
// F: local paths (one per line); T: plain text or a URI list; G: an opaque
// in-process graph ticket. D + x LF y LF + payload is a completed drop.
// Coordinates are in the same logical units as the graph canvas.
#ifndef APERTURE_TRANSFER_H
#define APERTURE_TRANSFER_H
enum {
    AP_STOP = 0, AP_START, AP_POLL, AP_READ, AP_WRITE, AP_DRAG, AP_READ_FILES
};
#define AP_TRANSFER_BYTES (2 * 1024 * 1024 + 8192)
#define AP_TRANSFER_FILES 512
#define AP_GRAPH_TYPE "application/x-aperture-selection"
#endif
