/* Windows n'active BitLocker que sur ses propres systemes de fichiers, reconnus au premier secteur. Pendant l'activation, ce
 * secteur imite NTFS et l'original attend au bout de l'en-tete de 4 Kio, que FATX n'utilise pas. Avec des secteurs de 512 octets,
 * la copie est ecrite et videe avant le faux ; avec des secteurs de 4096, les deux partent dans la meme ecriture. A tout moment,
 * une coupure laisse donc l'original quelque part, et le driver le remet au montage. */
#include "fatx.h"
#include <string.h>
#define TAIL (FATX_PAGE - 512)
#define FAKE_CRC 272
static uint32_t crc(const uint8_t *p, size_t n) { uint32_t c = ~0u; int i; while (n--) { c ^= *p++; for (i = 0; i < 8; i++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); } return ~c; }
static void w32(uint8_t *p, uint32_t x) { int i; for (i = 0; i < 4; i++) p[i] = (uint8_t)(x >> 8 * i); }
static uint32_t r32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static int ours(const uint8_t *p) { return !memcmp(p, "FATX", 4) || !memcmp(p, "XTAF", 4); }
static int put(const fatx_io *io, uint32_t at, const uint8_t *p, uint32_t n) { return io->write(io->ctx, at, p, n) || io->flush(io->ctx) ? FATX_EIO : 0; }

uint32_t fatx_masked(const uint8_t *p)
{
    return !memcmp(p + 3, "NTFS    ", 8) && !memcmp(p + 256, "FATXMASQ", 8) && r32(p + FAKE_CRC) == crc(p + 256, 16) &&
           ours(p + TAIL) && r32(p + 264) == crc(p + TAIL, 512) ? TAIL : 0;
}
int fatx_mask(const fatx_io *io, uint64_t size, uint32_t sector)
{
    uint8_t *b = io->alloc(io->ctx, FATX_PAGE), *s, fill; uint64_t last = size / sector - 1; int e = FATX_EIO, i;
    if (!b) return FATX_ENOMEM;
    if (io->read(io->ctx, 0, b, FATX_PAGE)) goto end;
    s = b + TAIL; fill = s[0];
    if (!ours(b)) { e = FATX_EFORMAT; goto end; }
    for (i = 0; i < 512; i++) if (s[i] != fill || (fill && fill != 0xFF)) { e = FATX_EINVAL; goto end; }
    memcpy(s, b, 512);
    if (sector == 512 && (e = put(io, TAIL, s, 512)) != 0) goto end;
    memset(b, 0, 512); memcpy(b, "\xEB\x52\x90NTFS    ", 11); b[11] = (uint8_t)sector; b[12] = (uint8_t)(sector >> 8); b[13] = (uint8_t)(4096 / sector);
    b[21] = 0xF8; b[24] = 63; b[26] = 255; b[36] = b[38] = 0x80; for (i = 0; i < 8; i++) b[40 + i] = (uint8_t)(last >> 8 * i);
    b[48] = 1; b[56] = 2;                       /* la table FATX : NTFS n'y trouve pas sa MFT et ne monte pas ce volume */
    b[64] = 0xF6; b[68] = 1; memcpy(b + 72, s, 8);
    memcpy(b + 256, "FATXMASQ", 8); w32(b + 264, crc(s, 512)); w32(b + 268, fill); w32(b + FAKE_CRC, crc(b + 256, 16)); b[510] = 0x55; b[511] = 0xAA;
    e = put(io, 0, b, sector);
end:
    io->release(io->ctx, b); return e;
}
int fatx_unmask(const fatx_io *io, uint32_t sector)
{
    uint8_t *b = io->alloc(io->ctx, FATX_PAGE), fill = 0xFF; int e = FATX_EIO, back = 0;
    if (!b) return FATX_ENOMEM;
    if (io->read(io->ctx, 0, b, FATX_PAGE)) goto end;
    e = 0;
    if (fatx_masked(b)) { fill = b[268]; back = 1; memcpy(b, b + TAIL, 512); }
    else if (!ours(b) || memcmp(b, b + TAIL, 512)) goto end;        /* sinon une copie est restee seule */
    if (sector == 512 && back && (e = put(io, 0, b, 512)) != 0) goto end;
    memset(b + TAIL, fill, 512);
    e = sector == 512 ? put(io, TAIL, b + TAIL, 512) : put(io, 0, b, sector);
    if (!e) e = back;
end:
    io->release(io->ctx, b); return e;
}
