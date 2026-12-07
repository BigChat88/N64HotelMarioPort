/* inflate.h - raw deflate decoder (see inflate.c) */
#ifndef N64_INFLATE_H
#define N64_INFLATE_H

/* Decode a whole raw deflate stream. Returns the bytes written, or -1 if the data is damaged or doesn't fit. */
long inflate_raw(const void *in, unsigned long in_size, void *out, unsigned long out_size);

#endif
