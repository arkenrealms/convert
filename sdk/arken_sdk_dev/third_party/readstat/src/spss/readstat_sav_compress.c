#include <string.h>
#include <stdint.h>

#include "../readstat.h"
#include "../readstat_bits.h"
#include "../readstat_iconv.h"
#include "readstat_sav.h"
#include "readstat_sav_compress.h"

void sav_decompress_row(struct sav_row_stream_s *state) {
    double fp_value;
    uint64_t missing_value = state->bswap ? byteswap8(state->missing_value) : state->missing_value;
    int i = 8 - state->i;
    while (1) {
        if (i == 8) {
            if (state->avail_in < 8) {
                state->status = SAV_ROW_STREAM_NEED_DATA;
                goto done;
            }

            memcpy(state->chunk, state->next_in, 8);
            state->next_in += 8;
            state->avail_in -= 8;
            i = 0;
        }

        while (i<8) {
            switch (state->chunk[i]) {
                case 0:
                    break;
                case 252:
                    state->status = SAV_ROW_STREAM_FINISHED_ALL;
                    goto done;
                case 253:
                    if (state->avail_in < 8) {
                        state->status = SAV_ROW_STREAM_NEED_DATA;
                        goto done;
                    }
                    memcpy(state->next_out, state->next_in, 8);
                    state->next_out += 8;
                    state->avail_out -= 8;
                    state->next_in += 8;
                    state->avail_in -= 8;
                    break;
                case 254:
                    memset(state->next_out, ' ', 8);
                    state->next_out += 8;
                    state->avail_out -= 8;
                    break;
                case 255:
                    memcpy(state->next_out, &missing_value, sizeof(uint64_t));
                    state->next_out += 8;
                    state->avail_out -= 8;
                    break;
                default:
                    fp_value = state->chunk[i] - state->bias;
                    fp_value = state->bswap ? byteswap_double(fp_value) : fp_value;
                    memcpy(state->next_out, &fp_value, sizeof(double));
                    state->next_out += 8;
                    state->avail_out -= 8;
                    break;
            }
            i++;
            if (state->avail_out < 8) {
                state->status = SAV_ROW_STREAM_FINISHED_ROW;
                goto done;
            }
        }
    }
done:
    state->i = 8 - i;
}
