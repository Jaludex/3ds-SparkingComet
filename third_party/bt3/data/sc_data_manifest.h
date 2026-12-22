#ifndef SC_DATA_MANIFEST_H
#define SC_DATA_MANIFEST_H

#include <stddef.h>
#include <stdint.h>
#include "sc_formats.h"

#define SC_DATA_RUN_COUNT 2386u
#define SC_DATA_TOTAL_BYTES 210648u
#define SC_DATA_MANIFEST_HASH 0xF8FED3604600F8F3ull

extern const ScDataRun g_sc_data_runs[SC_DATA_RUN_COUNT];
ScStatus sc_scdb_hydrate(const uint8_t *buf, size_t buf_len);

#endif /* SC_DATA_MANIFEST_H */
