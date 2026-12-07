// The interface's text (text.h): letters from Inter, rasterised by stb_truetype; emoji from Noto Color Emoji, whose
// pictures are PNGs inside the font (the CBDT table), found here through its character map and its ligatures (a
// flag is two letters, a family four people joined) and decoded here too. Each shape is drawn once, into a page of
// pixels, and then it is a rectangle of that page.
#include "text.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <map>
#include <string>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "../thirdparty/stb_truetype.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace {

typedef std::vector<uint8_t> Bytes;

bool ReadFile(const std::string &path, Bytes *out)
{
    FILE *file = fopen(path.c_str(), "rb");
    if (file == NULL)
        return false;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    out->resize(size > 0 ? (size_t)size : 0);
    bool whole = size > 0 && fread(out->data(), 1, (size_t)size, file) == (size_t)size;
    fclose(file);
    return whole;
}

// ---- inflate (RFC 1951), for the PNGs ----

struct BitReader {
    const uint8_t *in;
    size_t size, at;
    uint32_t held;
    int count;
    bool bad;
};

int Bits(BitReader &reader, int need)
{
    uint32_t value = reader.held;
    while (reader.count < need) {
        if (reader.at >= reader.size) {
            reader.bad = true;
            return 0;
        }
        value |= (uint32_t)reader.in[reader.at++] << reader.count;
        reader.count += 8;
    }
    reader.held = value >> need;
    reader.count -= need;
    return (int)(value & ((1u << need) - 1));
}

struct Huffman {
    short count[16];
    short symbol[288];
};

void Build(Huffman &huffman, const short *lengths, int n)
{
    short offsets[16];
    memset(huffman.count, 0, sizeof(huffman.count));
    for (int i = 0; i < n; i++)
        huffman.count[lengths[i]]++;
    huffman.count[0] = 0;
    offsets[1] = 0;
    for (int length = 1; length < 15; length++)
        offsets[length + 1] = offsets[length] + huffman.count[length];
    for (int i = 0; i < n; i++)
        if (lengths[i] != 0)
            huffman.symbol[offsets[lengths[i]]++] = (short)i;
}

int Decode(BitReader &reader, const Huffman &huffman)
{
    int code = 0, first = 0, index = 0;
    for (int length = 1; length <= 15; length++) {
        code |= Bits(reader, 1);
        int count = huffman.count[length];
        if (code - count < first)
            return huffman.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
        if (reader.bad)
            break;
    }
    reader.bad = true;
    return 0;
}

bool Inflate(const uint8_t *in, size_t size, Bytes *out)
{
    static const short lengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                         31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const short lengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                          2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const short distanceBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                           193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const short distanceExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                            6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    BitReader reader = {in, size, 0, 0, 0, false};
    int last;
    do {
        last = Bits(reader, 1);
        int type = Bits(reader, 2);
        if (type == 0) {
            reader.held = 0;
            reader.count = 0;
            if (reader.at + 4 > size)
                return false;
            size_t length = in[reader.at] | (in[reader.at + 1] << 8);
            reader.at += 4;
            if (reader.at + length > size)
                return false;
            out->insert(out->end(), in + reader.at, in + reader.at + length);
            reader.at += length;
        } else if (type == 1 || type == 2) {
            Huffman literals, distances;
            short lengths[320];
            if (type == 1) {
                int i = 0;
                for (; i < 144; i++)
                    lengths[i] = 8;
                for (; i < 256; i++)
                    lengths[i] = 9;
                for (; i < 280; i++)
                    lengths[i] = 7;
                for (; i < 288; i++)
                    lengths[i] = 8;
                Build(literals, lengths, 288);
                for (i = 0; i < 30; i++)
                    lengths[i] = 5;
                Build(distances, lengths, 30);
            } else {
                int nLiterals = Bits(reader, 5) + 257, nDistances = Bits(reader, 5) + 1, nCodes = Bits(reader, 4) + 4;
                if (nLiterals > 286 || nDistances > 30)
                    return false;
                memset(lengths, 0, sizeof(lengths));
                for (int i = 0; i < nCodes; i++)
                    lengths[order[i]] = (short)Bits(reader, 3);
                Huffman codes;
                Build(codes, lengths, 19);
                int index = 0;
                while (index < nLiterals + nDistances && !reader.bad) {
                    int symbol = Decode(reader, codes);
                    if (symbol < 16) {
                        lengths[index++] = (short)symbol;
                        continue;
                    }
                    int value = 0, repeat;
                    if (symbol == 16) {
                        if (index == 0)
                            return false;
                        value = lengths[index - 1];
                        repeat = 3 + Bits(reader, 2);
                    } else if (symbol == 17) {
                        repeat = 3 + Bits(reader, 3);
                    } else {
                        repeat = 11 + Bits(reader, 7);
                    }
                    if (index + repeat > nLiterals + nDistances)
                        return false;
                    while (repeat--)
                        lengths[index++] = (short)value;
                }
                if (reader.bad)
                    return false;
                short distanceLengths[32];
                memcpy(distanceLengths, lengths + nLiterals, sizeof(short) * nDistances);
                Build(literals, lengths, nLiterals);
                Build(distances, distanceLengths, nDistances);
            }
            for (;;) {
                int symbol = Decode(reader, literals);
                if (reader.bad)
                    return false;
                if (symbol < 256) {
                    out->push_back((uint8_t)symbol);
                } else if (symbol == 256) {
                    break;
                } else {
                    symbol -= 257;
                    if (symbol >= 29)
                        return false;
                    int length = lengthBase[symbol] + Bits(reader, lengthExtra[symbol]);
                    int code = Decode(reader, distances);
                    if (reader.bad || code >= 30)
                        return false;
                    size_t distance = (size_t)distanceBase[code] + Bits(reader, distanceExtra[code]);
                    if (distance > out->size())
                        return false;
                    size_t from = out->size() - distance;
                    for (int i = 0; i < length; i++)
                        out->push_back((*out)[from + i]);
                }
            }
        } else {
            return false;
        }
    } while (!last && !reader.bad);
    return !reader.bad;
}

// ---- PNG, as the emoji font has them: 8 bits a channel or a palette, not interlaced ----

uint32_t Be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

uint16_t Be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

bool DecodePng(const uint8_t *png, size_t size, int *width, int *height, Bytes *rgba)
{
    static const uint8_t signature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (size < 8 || memcmp(png, signature, 8) != 0)
        return false;
    int w = 0, h = 0, depth = 0, type = 0;
    uint8_t palette[256][4];
    memset(palette, 255, sizeof(palette));
    Bytes packed;
    for (size_t at = 8; at + 12 <= size;) {
        uint32_t length = Be32(png + at);
        const uint8_t *name = png + at + 4, *data = png + at + 8;
        if (at + 12 + length > size)
            return false;
        if (memcmp(name, "IHDR", 4) == 0 && length >= 13) {
            w = (int)Be32(data);
            h = (int)Be32(data + 4);
            depth = data[8];
            type = data[9];
            if (data[12] != 0 || w <= 0 || h <= 0 || w > 4096 || h > 4096)
                return false;
        } else if (memcmp(name, "PLTE", 4) == 0) {
            for (uint32_t i = 0; i < length / 3 && i < 256; i++)
                memcpy(palette[i], data + i * 3, 3);
        } else if (memcmp(name, "tRNS", 4) == 0 && type == 3) {
            for (uint32_t i = 0; i < length && i < 256; i++)
                palette[i][3] = data[i];
        } else if (memcmp(name, "IDAT", 4) == 0) {
            packed.insert(packed.end(), data, data + length);
        } else if (memcmp(name, "IEND", 4) == 0) {
            break;
        }
        at += 12 + length;
    }
    int channels = type == 0 ? 1 : type == 2 ? 3 : type == 3 ? 1 : type == 4 ? 2 : type == 6 ? 4 : 0;
    if (channels == 0 || packed.size() < 2 || (depth != 8 && depth != 16 && !(depth < 8 && (type == 0 || type == 3))))
        return false;
    int bits = channels * depth;
    size_t step = bits >= 8 ? bits / 8 : 1;
    size_t stride = ((size_t)w * bits + 7) / 8;
    Bytes raw;
    raw.reserve((stride + 1) * h);
    if (!Inflate(packed.data() + 2, packed.size() - 2, &raw) || raw.size() < (stride + 1) * (size_t)h)
        return false;
    Bytes before(stride, 0);
    rgba->resize((size_t)w * h * 4);
    for (int y = 0; y < h; y++) {
        uint8_t *row = raw.data() + (stride + 1) * y + 1;
        int filter = row[-1];
        for (size_t i = 0; i < stride; i++) {
            int a = i >= step ? row[i - step] : 0, b = before[i], c = i >= step ? before[i - step] : 0;
            int add = 0;
            if (filter == 1) {
                add = a;
            } else if (filter == 2) {
                add = b;
            } else if (filter == 3) {
                add = (a + b) / 2;
            } else if (filter == 4) {
                int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
                add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            row[i] = (uint8_t)(row[i] + add);
        }
        memcpy(before.data(), row, stride);
        uint8_t *out = rgba->data() + (size_t)y * w * 4;
        size_t sample = depth == 16 ? 2 : 1;
        for (int x = 0; x < w; x++, out += 4) {
            if (depth < 8) {
                int shift = 8 - depth - (x * depth) % 8;
                int value = (row[(x * depth) / 8] >> shift) & ((1 << depth) - 1);
                if (type == 3) {
                    memcpy(out, palette[value], 4);
                } else {
                    out[0] = out[1] = out[2] = (uint8_t)(value * 255 / ((1 << depth) - 1));
                    out[3] = 255;
                }
                continue;
            }
            const uint8_t *in = row + (size_t)x * channels * sample;
            if (type == 3) {
                memcpy(out, palette[in[0]], 4);
            } else if (type == 0 || type == 4) {
                out[0] = out[1] = out[2] = in[0];
                out[3] = type == 4 ? in[sample] : 255;
            } else {
                out[0] = in[0];
                out[1] = in[sample];
                out[2] = in[sample * 2];
                out[3] = type == 6 ? in[sample * 3] : 255;
            }
        }
    }
    *width = w;
    *height = h;
    return true;
}

// ---- the emoji font ----

struct Ligature {
    std::vector<uint16_t> rest;  // the glyphs after the first
    uint16_t glyph;
};

struct EmojiFont {
    Bytes file;
    struct Group {
        uint32_t first, last, glyph;
    };
    std::vector<Group> groups;
    struct Index {
        uint16_t first, last;
        size_t offsets;  // where its array of offsets is, in the file
        size_t images;   // where its pictures start, in the file
    };
    std::vector<Index> indexes;
    std::map<uint16_t, std::vector<Ligature> > ligatures;
    int strike;  // the pictures' pixels to the em

    bool Table(const char *tag, size_t *offset, size_t *length) const
    {
        if (file.size() < 12)
            return false;
        int tables = Be16(&file[4]);
        for (int i = 0; i < tables; i++) {
            const uint8_t *record = &file[12 + 16 * i];
            if (12 + 16 * (size_t)(i + 1) > file.size())
                return false;
            if (memcmp(record, tag, 4) == 0) {
                *offset = Be32(record + 8);
                *length = Be32(record + 12);
                return *offset + *length <= file.size();
            }
        }
        return false;
    }

    void ReadLigatures(size_t table)
    {
        const uint8_t *base = &file[table];
        if (Be16(base) != 1)
            return;
        // the first glyphs, in the order the sets come
        std::vector<uint16_t> covered;
        const uint8_t *coverage = base + Be16(base + 2);
        if (Be16(coverage) == 1) {
            for (int i = 0; i < Be16(coverage + 2); i++)
                covered.push_back(Be16(coverage + 4 + 2 * i));
        } else {
            for (int i = 0; i < Be16(coverage + 2); i++) {
                const uint8_t *range = coverage + 4 + 6 * i;
                for (int glyph = Be16(range); glyph <= Be16(range + 2); glyph++)
                    covered.push_back((uint16_t)glyph);
            }
        }
        int sets = Be16(base + 4);
        for (int i = 0; i < sets && i < (int)covered.size(); i++) {
            const uint8_t *set = base + Be16(base + 6 + 2 * i);
            for (int j = 0; j < Be16(set); j++) {
                const uint8_t *entry = set + Be16(set + 2 + 2 * j);
                Ligature ligature;
                ligature.glyph = Be16(entry);
                for (int k = 0; k + 1 < Be16(entry + 2); k++)
                    ligature.rest.push_back(Be16(entry + 4 + 2 * k));
                ligatures[covered[i]].push_back(ligature);
            }
        }
    }

    bool Read(const std::string &path)
    {
        size_t offset, length;
        if (!ReadFile(path, &file) || !Table("cmap", &offset, &length))
            return false;
        for (int i = 0; i < Be16(&file[offset + 2]); i++) {
            size_t table = offset + Be32(&file[offset + 4 + 8 * i + 4]);
            if (Be16(&file[table]) != 12)
                continue;
            uint32_t count = Be32(&file[table + 12]);
            for (uint32_t g = 0; g < count; g++) {
                const uint8_t *group = &file[table + 16 + 12 * g];
                Group entry = {Be32(group), Be32(group + 4), Be32(group + 8)};
                groups.push_back(entry);
            }
        }
        size_t pictures, index;
        if (groups.empty() || !Table("CBDT", &pictures, &length) || !Table("CBLC", &index, &length))
            return false;
        // the first size is the only one
        const uint8_t *size = &file[index + 8];
        size_t array = index + Be32(size);
        strike = size[44];
        for (uint32_t i = 0; i < Be32(size + 8); i++) {
            const uint8_t *entry = &file[array + 8 * i];
            size_t table = array + Be32(entry + 4);
            // offsets of 4 bytes, pictures with small metrics and a PNG: the font's only kind
            if (Be16(&file[table]) != 1 || Be16(&file[table + 2]) != 17)
                continue;
            Index found = {Be16(entry), Be16(entry + 2), table + 8, pictures + Be32(&file[table + 4])};
            indexes.push_back(found);
        }
        if (Table("GSUB", &offset, &length)) {
            size_t lookups = offset + Be16(&file[offset + 8]);
            for (int i = 0; i < Be16(&file[lookups]); i++) {
                size_t lookup = lookups + Be16(&file[lookups + 2 + 2 * i]);
                int type = Be16(&file[lookup]);
                for (int j = 0; j < Be16(&file[lookup + 4]); j++) {
                    size_t table = lookup + Be16(&file[lookup + 6 + 2 * j]);
                    if (type == 7 && Be16(&file[table + 2]) == 4)
                        ReadLigatures(table + Be32(&file[table + 4]));
                    else if (type == 4)
                        ReadLigatures(table);
                }
            }
        }
        return !indexes.empty() && strike > 0;
    }

    // 0 when the font has no glyph for it
    uint16_t Glyph(uint32_t character) const
    {
        for (size_t i = 0; i < groups.size(); i++)
            if (character >= groups[i].first && character <= groups[i].last)
                return (uint16_t)(groups[i].glyph + (character - groups[i].first));
        return 0;
    }

    // The glyph's picture, and how far the pen moves after it, in the strike's pixels.
    bool Picture(uint16_t glyph, int *width, int *height, int *advance, Bytes *rgba) const
    {
        for (size_t i = 0; i < indexes.size(); i++) {
            const Index &index = indexes[i];
            if (glyph < index.first || glyph > index.last)
                continue;
            size_t at = index.offsets + 4 * (size_t)(glyph - index.first);
            uint32_t from = Be32(&file[at]), to = Be32(&file[at + 4]);
            if (to <= from + 9 || index.images + to > file.size())
                return false;
            const uint8_t *data = &file[index.images + from];
            *advance = data[4];
            return DecodePng(data + 9, Be32(data + 5), width, height, rgba);
        }
        return false;
    }
};

// ---- the pages ----

struct Page {
    Bytes pixels;
    bool changed;
    int x, y, row;  // where the next shape goes, and the height of the row being filled
};

struct Shape {
    int page, x, y, width, height;  // in the page; a width of 0 for a shape with nothing to draw (a space)
    float left, top;                // from the pen, on the baseline, to the shape's top left
    float advance;
    bool colour;
};

bool ready;
stbtt_fontinfo fonts[MP_TEXT_FONTS];
Bytes fontFiles[MP_TEXT_FONTS];
EmojiFont emoji;
std::vector<Page> pages;
std::map<uint64_t, Shape> shapes;

// A place for a shape of that size, with a pixel of nothing around it.
bool Place(int width, int height, Shape *shape)
{
    if (width + 2 > MP_TEXT_PAGE || height + 2 > MP_TEXT_PAGE)
        return false;
    if (pages.empty() || pages.back().x + width + 2 > MP_TEXT_PAGE) {
        if (!pages.empty()) {
            pages.back().y += pages.back().row;
            pages.back().x = 0;
            pages.back().row = 0;
        }
    }
    if (pages.empty() || pages.back().y + height + 2 > MP_TEXT_PAGE) {
        Page page;
        page.pixels.assign((size_t)MP_TEXT_PAGE * MP_TEXT_PAGE * 4, 0);
        page.changed = true;
        page.x = page.y = page.row = 0;
        pages.push_back(page);
    }
    Page &page = pages.back();
    shape->page = (int)pages.size() - 1;
    shape->x = page.x + 1;
    shape->y = page.y + 1;
    shape->width = width;
    shape->height = height;
    page.x += width + 2;
    if (height + 2 > page.row)
        page.row = height + 2;
    page.changed = true;
    return true;
}

const Shape *Letter(int font, int pixels, int glyph)
{
    uint64_t key = ((uint64_t)font << 48) | ((uint64_t)pixels << 32) | (uint32_t)glyph;
    std::map<uint64_t, Shape>::iterator found = shapes.find(key);
    if (found != shapes.end())
        return &found->second;
    Shape shape = {};
    float scale = stbtt_ScaleForMappingEmToPixels(&fonts[font], (float)pixels);
    int advance, bearing, x0, y0, x1, y1;
    stbtt_GetGlyphHMetrics(&fonts[font], glyph, &advance, &bearing);
    stbtt_GetGlyphBitmapBox(&fonts[font], glyph, scale, scale, &x0, &y0, &x1, &y1);
    shape.advance = advance * scale;
    shape.left = (float)x0;
    shape.top = (float)y0;
    int width = x1 - x0, height = y1 - y0;
    if (width > 0 && height > 0 && Place(width, height, &shape)) {
        Bytes alpha((size_t)width * height);
        stbtt_MakeGlyphBitmap(&fonts[font], alpha.data(), width, height, width, scale, scale, glyph);
        uint8_t *page = pages[shape.page].pixels.data();
        for (int y = 0; y < height; y++) {
            uint8_t *out = page + ((size_t)(shape.y + y) * MP_TEXT_PAGE + shape.x) * 4;
            for (int x = 0; x < width; x++, out += 4) {
                out[0] = out[1] = out[2] = 255;
                out[3] = alpha[(size_t)y * width + x];
            }
        }
    }
    return &shapes.insert(std::make_pair(key, shape)).first->second;
}

const Shape *Emoji(int pixels, uint16_t glyph)
{
    uint64_t key = ((uint64_t)MP_TEXT_FONTS << 48) | ((uint64_t)pixels << 32) | glyph;
    std::map<uint64_t, Shape>::iterator found = shapes.find(key);
    if (found != shapes.end())
        return &found->second;
    Shape shape = {};
    shape.colour = true;
    int width, height, advance;
    Bytes picture;
    if (emoji.Picture(glyph, &width, &height, &advance, &picture)) {
        // a little larger than the letters' em, as a browser draws them, and sat on the line's descent
        float scale = pixels * 1.12f / emoji.strike;
        int w = (int)ceilf(width * scale), h = (int)ceilf(height * scale);
        shape.advance = (float)w + pixels * 0.06f;
        shape.left = pixels * 0.03f;
        shape.top = -(float)h + pixels * 0.22f;
        if (w > 0 && h > 0 && Place(w, h, &shape)) {
            // each pixel is the mean of the picture's pixels it covers, weighted by how solid they are
            uint8_t *page = pages[shape.page].pixels.data();
            for (int y = 0; y < h; y++) {
                int fromY = y * height / h, toY = (y + 1) * height / h;
                if (toY <= fromY)
                    toY = fromY + 1;
                uint8_t *out = page + ((size_t)(shape.y + y) * MP_TEXT_PAGE + shape.x) * 4;
                for (int x = 0; x < w; x++, out += 4) {
                    int fromX = x * width / w, toX = (x + 1) * width / w;
                    if (toX <= fromX)
                        toX = fromX + 1;
                    uint32_t sum[4] = {0, 0, 0, 0};
                    for (int sy = fromY; sy < toY && sy < height; sy++) {
                        for (int sx = fromX; sx < toX && sx < width; sx++) {
                            const uint8_t *in = &picture[((size_t)sy * width + sx) * 4];
                            sum[0] += in[0] * in[3];
                            sum[1] += in[1] * in[3];
                            sum[2] += in[2] * in[3];
                            sum[3] += in[3];
                        }
                    }
                    int count = (toY - fromY) * (toX - fromX);
                    if (sum[3] != 0) {
                        out[0] = (uint8_t)(sum[0] / sum[3]);
                        out[1] = (uint8_t)(sum[1] / sum[3]);
                        out[2] = (uint8_t)(sum[2] / sum[3]);
                        out[3] = (uint8_t)(sum[3] / count);
                    }
                }
            }
        }
    }
    return &shapes.insert(std::make_pair(key, shape)).first->second;
}

// The character at `text`, and how many bytes it takes. A byte that starts none is U+FFFD.
uint32_t NextCharacter(const char *text, int *bytes)
{
    const uint8_t *in = (const uint8_t *)text;
    int length = in[0] < 0x80 ? 1 : (in[0] & 0xe0) == 0xc0 ? 2 : (in[0] & 0xf0) == 0xe0 ? 3 : (in[0] & 0xf8) == 0xf0 ? 4 : 0;
    if (length == 0) {
        *bytes = 1;
        return 0xfffd;
    }
    uint32_t character = length == 1 ? in[0] : in[0] & (0xff >> (length + 1));
    for (int i = 1; i < length; i++) {
        if ((in[i] & 0xc0) != 0x80) {
            *bytes = i;
            return 0xfffd;
        }
        character = (character << 6) | (in[i] & 0x3f);
    }
    *bytes = length;
    return character;
}

// What joins emoji or changes one without being drawn by itself.
bool IsJoiner(uint32_t character)
{
    return character == 0x200d || character == 0xfe0f || (character >= 0xe0020 && character <= 0xe007f);
}

// Whether the character is the emoji font's to draw: not what Inter writes (digits, #, ©), which that font only
// has for its keycaps.
uint16_t EmojiGlyph(uint32_t character)
{
    if (character < 0x2000 && stbtt_FindGlyphIndex(&fonts[0], (int)character) != 0)
        return 0;
    return emoji.Glyph(character);
}

}  // namespace

bool MpTextInit(const char *folder)
{
    static const char *names[MP_TEXT_FONTS] = {"Inter-Regular.ttf", "Inter-SemiBold.ttf"};
    ready = false;
    std::string base = std::string(folder) + "/";
    for (int i = 0; i < MP_TEXT_FONTS; i++) {
        if (!ReadFile(base + names[i], &fontFiles[i]) || !stbtt_InitFont(&fonts[i], fontFiles[i].data(), 0)) {
            fprintf(stderr, "mp: no font %s%s\n", base.c_str(), names[i]);
            return false;
        }
    }
    if (!emoji.Read(base + "NotoColorEmoji.ttf")) {
        fprintf(stderr, "mp: no emoji font in %s\n", base.c_str());
        return false;
    }
    ready = true;
    return true;
}

float MpTextLineHeight(int pixels)
{
    return ceilf(pixels * 1.5f);
}

float MpTextLine(int font, int pixels, const char *text, float x, float y, float limit, std::vector<MpTextQuad> *quads)
{
    if (!ready || pixels <= 0 || font < 0 || font >= MP_TEXT_FONTS)
        return 0.0f;
    float scale = stbtt_ScaleForMappingEmToPixels(&fonts[0], (float)pixels);
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(&fonts[0], &ascent, &descent, &gap);
    float baseline = roundf(y + (MpTextLineHeight(pixels) - (ascent - descent) * scale) * 0.5f + ascent * scale);
    float pen = 0.0f;
    int previous = 0;
    while (*text != 0) {
        int bytes;
        uint32_t character = NextCharacter(text, &bytes);
        const Shape *shape = NULL;
        uint16_t first = IsJoiner(character) ? 0 : EmojiGlyph(character);
        if (first != 0) {
            // the longest run of the emoji font's glyphs from here that it draws as one (a flag, a skin, a family)
            std::vector<uint16_t> run;
            std::vector<int> ends;  // the bytes taken once each glyph of the run is
            int taken = bytes;
            run.push_back(first);
            ends.push_back(taken);
            while (text[taken] != 0 && run.size() < 16) {
                int more;
                uint32_t next = NextCharacter(text + taken, &more);
                uint16_t glyph = next == 0xfe0f ? 0 : emoji.Glyph(next);
                if (glyph == 0 && next != 0xfe0f)
                    break;
                taken += more;
                if (glyph != 0) {
                    run.push_back(glyph);
                    ends.push_back(taken);
                } else {
                    ends.back() = taken;  // the selector goes with the glyph before it
                }
            }
            uint16_t glyph = first;
            size_t used = 1;
            std::map<uint16_t, std::vector<Ligature> >::const_iterator sets = emoji.ligatures.find(first);
            if (sets != emoji.ligatures.end()) {
                for (size_t i = 0; i < sets->second.size(); i++) {
                    const Ligature &ligature = sets->second[i];
                    if (ligature.rest.size() + 1 <= used || ligature.rest.size() + 1 > run.size())
                        continue;
                    if (memcmp(ligature.rest.data(), &run[1], ligature.rest.size() * sizeof(uint16_t)) == 0) {
                        glyph = ligature.glyph;
                        used = ligature.rest.size() + 1;
                    }
                }
            }
            bytes = ends[used - 1];
            shape = Emoji(pixels, glyph);
            previous = 0;
        } else if (IsJoiner(character) || character < 0x20) {
            text += bytes;
            continue;
        } else {
            int glyph = stbtt_FindGlyphIndex(&fonts[font], (int)character);
            if (previous != 0)
                pen += stbtt_GetGlyphKernAdvance(&fonts[font], previous, glyph) *
                       stbtt_ScaleForMappingEmToPixels(&fonts[font], (float)pixels);
            shape = Letter(font, pixels, glyph);
            previous = glyph;
        }
        if (limit > 0.0f && pen + shape->advance > limit)
            break;
        if (quads != NULL && shape->width > 0) {
            MpTextQuad quad;
            quad.x0 = roundf(x + pen + shape->left);
            quad.y0 = baseline + shape->top;
            quad.x1 = quad.x0 + shape->width;
            quad.y1 = quad.y0 + shape->height;
            quad.u0 = (float)shape->x / MP_TEXT_PAGE;
            quad.v0 = (float)shape->y / MP_TEXT_PAGE;
            quad.u1 = (float)(shape->x + shape->width) / MP_TEXT_PAGE;
            quad.v1 = (float)(shape->y + shape->height) / MP_TEXT_PAGE;
            quad.page = shape->page;
            quad.colour = shape->colour;
            quads->push_back(quad);
        }
        pen += shape->advance;
        text += bytes;
    }
    return pen;
}

bool MpTextDisc(int radius, MpTextQuad *quad)
{
    if (radius <= 0 || radius > 200)
        return false;
    uint64_t key = ((uint64_t)(MP_TEXT_FONTS + 1) << 48) | (uint32_t)radius;
    std::map<uint64_t, Shape>::iterator found = shapes.find(key);
    if (found == shapes.end()) {
        Shape shape = {};
        int side = radius * 2;
        if (!Place(side, side, &shape))
            return false;
        uint8_t *page = pages[shape.page].pixels.data();
        for (int y = 0; y < side; y++) {
            uint8_t *out = page + ((size_t)(shape.y + y) * MP_TEXT_PAGE + shape.x) * 4;
            for (int x = 0; x < side; x++, out += 4) {
                // how much of the pixel the disc covers, from its middle's distance to the edge
                float dx = x + 0.5f - radius, dy = y + 0.5f - radius;
                float inside = radius - sqrtf(dx * dx + dy * dy) + 0.5f;
                out[0] = out[1] = out[2] = 255;
                out[3] = (uint8_t)(255.0f * (inside < 0.0f ? 0.0f : inside > 1.0f ? 1.0f : inside));
            }
        }
        found = shapes.insert(std::make_pair(key, shape)).first;
    }
    const Shape &shape = found->second;
    quad->page = shape.page;
    quad->u0 = (float)shape.x / MP_TEXT_PAGE;
    quad->v0 = (float)shape.y / MP_TEXT_PAGE;
    quad->u1 = (float)(shape.x + shape.width) / MP_TEXT_PAGE;
    quad->v1 = (float)(shape.y + shape.height) / MP_TEXT_PAGE;
    quad->colour = false;
    return true;
}

int MpTextPages()
{
    return (int)pages.size();
}

const uint8_t *MpTextPage(int page)
{
    return pages[page].pixels.data();
}

bool MpTextPageChanged(int page)
{
    bool changed = pages[page].changed;
    pages[page].changed = false;
    return changed;
}

int MpTextCharBytes(const char *text)
{
    int bytes;
    NextCharacter(text, &bytes);
    return bytes;
}

#if defined(MP_TEXT_TEST)
// c++ -std=c++17 -DMP_TEXT_TEST text.cpp -o text-test && ./text-test <assets folder> <out.ppm>: lines of text drawn
// on a dark ground, to look at
int main(int argc, char **argv)
{
    if (argc < 3 || !MpTextInit(argv[1]))
        return 1;
    const char *lines[] = {
        "Mary  coucou tout le monde 👋🥰 — ça va ? Ærøskøbing ñ ü ß",
        "Dryxio  go aéroport, course dans 2 min 🏁 🇫🇷 🇲🇦 🇺🇸",
        "Kenza  jarrive en Infernus 🔥🔥 👍🏽 👨‍👩‍👧 🏳️‍🌈 ❤️ ©2026 #1",
        "Yanis  qui a mis une grenade dans ma caisse 😭💀 Привет",
    };
    const int width = 900, height = 260;
    Bytes image((size_t)width * height * 3, 30);
    float y = 10.0f;
    for (int i = 0; i < 4; i++) {
        int pixels = i == 3 ? 28 : 18 + i * 2;
        std::vector<MpTextQuad> quads;
        float wide = MpTextLine(i & 1, pixels, lines[i], 12.0f, y, 0.0f, &quads);
        printf("line %d: %d quads, %.1f wide\n", i, (int)quads.size(), wide);
        for (size_t q = 0; q < quads.size(); q++) {
            const MpTextQuad &quad = quads[q];
            const uint8_t *page = MpTextPage(quad.page);
            int sx = (int)(quad.u0 * MP_TEXT_PAGE + 0.5f), sy = (int)(quad.v0 * MP_TEXT_PAGE + 0.5f);
            for (int py = 0; py < (int)(quad.y1 - quad.y0); py++) {
                for (int px = 0; px < (int)(quad.x1 - quad.x0); px++) {
                    int ox = (int)quad.x0 + px, oy = (int)quad.y0 + py;
                    if (ox < 0 || oy < 0 || ox >= width || oy >= height)
                        continue;
                    const uint8_t *in = page + ((size_t)(sy + py) * MP_TEXT_PAGE + sx + px) * 4;
                    uint8_t *out = &image[((size_t)oy * width + ox) * 3];
                    for (int c = 0; c < 3; c++)
                        out[c] = (uint8_t)((in[c] * in[3] + out[c] * (255 - in[3])) / 255);
                }
            }
        }
        y += MpTextLineHeight(pixels) + 8.0f;
    }
    FILE *file = fopen(argv[2], "wb");
    fprintf(file, "P6\n%d %d\n255\n", width, height);
    fwrite(image.data(), 1, image.size(), file);
    fclose(file);
    printf("%d pages, %d ligature sets\n", MpTextPages(), (int)emoji.ligatures.size());
    return 0;
}
#endif
