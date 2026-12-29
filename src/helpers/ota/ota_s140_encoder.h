// Deterministic Upkr --nrf52 encoder shared by the loader and the
// direct-MBR receiver. Call only with the low scratch and arena reserved.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#define SDPACK_BLOCK 16384u
enum {
  sdpack_STEP  = 512,
  sdpack_BITS  = 6144,
  sdpack_TREE  = 34,
  sdpack_GROUP = 103
};
typedef struct {
  uint16_t links[SDPACK_BLOCK];
  union {
    uint16_t heads[4096], decisions[sdpack_BITS];
  } work;
  uint8_t probs[720];
} sdpack_model_t;

_Static_assert(sizeof(sdpack_model_t) <= 65536, "Model exceeds mOTA arena");
// Used only during initial compression, before a delta has been received.
// The loader's .noinit begins at 0x20007f80. Leave the MBR page alone.
#ifdef OTA_DELTA_HOST_TEST
static sdpack_model_t sdpack_storage;
static uint32_t       sdpack_scratch[0x6f00 / 4];
  #define SDPACK_MODEL (&sdpack_storage)
  #define sdpack_block ((uint8_t *)sdpack_scratch)
#else
  #define SDPACK_MODEL ((sdpack_model_t *)0x20030000u)
  #define sdpack_block ((uint8_t *)0x20001000u)
#endif
#define sdpack_work  (SDPACK_MODEL->work)
#define sdpack_links (SDPACK_MODEL->links)
#define sdpack_probs (SDPACK_MODEL->probs)
static unsigned sdpack_used;
static bool     sdpack_record;

static void sdpack_bit(unsigned ctx, unsigned value) {
  unsigned p = sdpack_probs[ctx];
  if (sdpack_record) {
    if (sdpack_used < sdpack_BITS) {
      sdpack_work.decisions[sdpack_used] = p | (value << 8);
    }
    ++sdpack_used;
  }
  sdpack_probs[ctx] = value ? p + ((276 - p) >> 5) : p - ((p + 20) >> 5);
}
static void sdpack_number(unsigned ctx, unsigned n) {
  for (; n > 1; n >>= 1, ctx += 2) {
    sdpack_bit(ctx, 1);
    sdpack_bit(ctx + 1, n & 1);
  }
  sdpack_bit(ctx, 0);
}
static unsigned sdpack_match(unsigned at, unsigned dist, unsigned n) {
  if (!dist) {
    return 0;
  }
  unsigned length = 0;
  while (at + length < n && sdpack_block[at + length] == sdpack_block[at + length - dist]) {
    ++length;
  }
  return length;
}
// Traverse backwards so the search can reuse each chain entry for the result.
static void sdpack_prepare(unsigned n) {
  memset(sdpack_work.heads, 0, sizeof sdpack_work.heads);
  for (unsigned i = 0; i + 2 < n; i++) {
    uint32_t key         = sdpack_block[i] | (sdpack_block[i + 1] << 8) | (sdpack_block[i + 2] << 16);
    unsigned h           = (key * 2654435761u) >> 20;
    sdpack_links[i]      = sdpack_work.heads[h];
    sdpack_work.heads[h] = i + 1;
  }
  sdpack_links[n - 2] = sdpack_links[n - 1] = 0;
  for (unsigned i = n - 2; i--;) {
    unsigned best = 0, dist = 0;
    for (unsigned j = sdpack_links[i], count = 0; j && count < 48; j = sdpack_links[j - 1], count++) {
      unsigned d   = i + 1 - j;
      unsigned len = sdpack_match(i, d, n);
      if (len >= 3 && len > best) {
        dist = d;
        best = len;
        if (len >= 64) {
          break;
        }
      }
    }
    sdpack_links[i] = dist;
  }
}
// Only keep the current slice of adaptive probabilities. Replay the prefix
// to recover the exact model for each slice, then emit its bits in reverse.
static void sdpack_parse(unsigned n, unsigned start) {
  sdpack_used = 0;
  memset(sdpack_probs, 128, sizeof sdpack_probs);
  unsigned last = 0;
  bool     prev = false;
  for (unsigned i = 0; i < start + sdpack_STEP; i++) {
    sdpack_record = i >= start;
    unsigned base = (i & 1) * 256, group = 514 + (i & 1) * sdpack_GROUP;
    unsigned flag = prev ? 512 + (i & 1) : base;
    if (i == n) {
      sdpack_bit(flag, 1);
      if (!prev) {
        sdpack_bit(group, 1);
      }
      sdpack_number(group + 1, 1);
      break;
    }
    unsigned d = sdpack_links[i], len = sdpack_match(i, d, n);
    if (last && !prev) {
      unsigned same = sdpack_match(i, last, n);
      if (same >= 2 && same + 1 >= len) {
        d   = last;
        len = same;
      }
    }
    if (len == 3 && d > 2048 && d != last) {
      len = 0;
    }
    if (len && len <= 7 && i + 1 < n && sdpack_links[i + 1] && sdpack_match(i + 1, sdpack_links[i + 1], n) > len + 1) {
      len = 0;
    }
    sdpack_bit(flag, len != 0);
    if (!len) {
      unsigned v = 1;
      for (unsigned m = 128; m; m >>= 1) {
        unsigned b = (sdpack_block[i] & m) != 0;
        sdpack_bit(base + v, b);
        v = v * 2 + b;
      }
    } else {
      if (!prev) {
        sdpack_bit(group, d != last);
      }
      if (prev || d != last) {
        sdpack_number(group + 1, d + 1);
      }
      sdpack_number(group + 1 + sdpack_TREE + (d > 256 ? sdpack_TREE : 0), len);
      last = d;
      i += len - 1;
    }
    prev = len != 0;
  }
}
static uint8_t *sdpack_pack(uint8_t *lo, uint8_t *end, unsigned n) {
  sdpack_prepare(n);
  uint32_t state = 4096;
  for (int start = (n / sdpack_STEP) * sdpack_STEP; start >= 0; start -= sdpack_STEP) {
    SDPACK_FEED();
    sdpack_parse(n, start);
    if (sdpack_used > sdpack_BITS) {
      return NULL;
    }
    while (sdpack_used) {
      unsigned code = sdpack_work.decisions[--sdpack_used], p = code & 255;
      unsigned freq = (code >> 8) ? p : 256 - p;
      if (state >= 4096 * freq) {
        if (end == lo) {
          return NULL;
        }
        *--end = (uint8_t)state;
        state >>= 8;
      }
      state = ((state / freq) << 8) + (state % freq) + ((code >> 8) ? 0 : p);
    }
  }
  while (state) {
    if (end == lo) {
      return NULL;
    }
    *--end = (uint8_t)state;
    state >>= 8;
  }
  return end;
}
