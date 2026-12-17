/* SHA-256, for checking that two files are the same. */
#ifndef CUBICLE_SHA256_H
#define CUBICLE_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint32_t state[8];
	uint64_t len;
	uint8_t block[64];
} Sha256;

void sha256_init(Sha256 *s);
void sha256_add(Sha256 *s, const uint8_t *data, size_t len);
void sha256_finish(Sha256 *s, uint8_t hash[32]);

#endif
