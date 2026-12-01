// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Compressed.h"

#include <array>
#include <cstring>

namespace bd {

namespace {

/// A small DEFLATE decoder in the manner of zlib's "puff": canonical Huffman codes decoded bit by bit.
class Inflater {
public:
    Inflater(const std::uint8_t* in, std::size_t size, std::size_t maxOut) : m_in(in), m_size(size), m_maxOut(maxOut) {}

    bool run(std::vector<std::uint8_t>& out, std::string& error) {
        try {
            bool last;
            do {
                last = bits(1);
                const int type = static_cast<int>(bits(2));
                if (type == 0) stored(out);
                else if (type == 1) fixed(out);
                else if (type == 2) dynamic(out);
                else throw Error("invalid block type");
            } while (!last);
            return true;
        } catch (const Error& e) {
            error = e.what;
            return false;
        }
    }
    std::size_t consumed() const { return m_pos - static_cast<std::size_t>(m_count / 8); }

private:
    struct Error {
        const char* what;
        explicit Error(const char* w) : what(w) {}
    };
    struct Huffman {
        std::array<short, 16> count{};
        std::array<short, 288> symbol{};
    };

    std::uint32_t bits(int need) {
        std::uint64_t v = m_buf;
        while (m_count < need) {
            if (m_pos >= m_size) throw Error("unexpected end of data");
            v |= std::uint64_t(m_in[m_pos++]) << m_count;
            m_count += 8;
        }
        m_buf = v >> need;
        m_count -= need;
        return static_cast<std::uint32_t>(v & ((std::uint64_t{1} << need) - 1));
    }

    void put(std::vector<std::uint8_t>& out, std::uint8_t b) {
        if (out.size() >= m_maxOut) throw Error("output too large");
        out.push_back(b);
    }

    void stored(std::vector<std::uint8_t>& out) {
        m_buf = 0;
        m_count = 0;
        if (m_pos + 4 > m_size) throw Error("unexpected end of data");
        const unsigned len = m_in[m_pos] | (m_in[m_pos + 1] << 8);
        const unsigned nlen = m_in[m_pos + 2] | (m_in[m_pos + 3] << 8);
        if (len != (~nlen & 0xFFFF)) throw Error("stored block length mismatch");
        m_pos += 4;
        if (m_pos + len > m_size) throw Error("unexpected end of data");
        for (unsigned i = 0; i < len; ++i) put(out, m_in[m_pos++]);
    }

    int decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= static_cast<int>(bits(1));
            const int count = h.count[static_cast<std::size_t>(len)];
            if (code - count < first) return h.symbol[static_cast<std::size_t>(index + (code - first))];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        throw Error("invalid Huffman code");
    }

    /// Builds a code from lengths; returns 0 when complete, > 0 when incomplete, < 0 when over-subscribed.
    static int construct(Huffman& h, const short* length, int n) {
        h.count.fill(0);
        for (int s = 0; s < n; ++s) ++h.count[static_cast<std::size_t>(length[s])];
        if (h.count[0] == n) return 0;
        int left = 1;
        for (int len = 1; len < 16; ++len) {
            left <<= 1;
            left -= h.count[static_cast<std::size_t>(len)];
            if (left < 0) return left;
        }
        std::array<short, 16> offs{};
        for (int len = 1; len < 15; ++len) offs[static_cast<std::size_t>(len + 1)] = static_cast<short>(offs[static_cast<std::size_t>(len)] + h.count[static_cast<std::size_t>(len)]);
        for (int s = 0; s < n; ++s)
            if (length[s] != 0) h.symbol[static_cast<std::size_t>(offs[static_cast<std::size_t>(length[s])]++)] = static_cast<short>(s);
        return left;
    }

    void codes(std::vector<std::uint8_t>& out, const Huffman& lencode, const Huffman& distcode) {
        static const short base[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const short extra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const short dists[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049,
                                      3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static const short dext[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int symbol = decode(lencode);
            if (symbol < 0) throw Error("invalid symbol");
            if (symbol < 256) {
                put(out, static_cast<std::uint8_t>(symbol));
            } else if (symbol == 256) {
                return;
            } else {
                symbol -= 257;
                if (symbol >= 29) throw Error("invalid length symbol");
                const unsigned len = static_cast<unsigned>(base[symbol]) + bits(extra[symbol]);
                const int d = decode(distcode);
                if (d < 0 || d >= 30) throw Error("invalid distance symbol");
                const std::size_t dist = static_cast<std::size_t>(dists[d]) + bits(dext[d]);
                if (dist > out.size()) throw Error("distance too far back");
                for (unsigned i = 0; i < len; ++i) put(out, out[out.size() - dist]);
            }
        }
    }

    void fixed(std::vector<std::uint8_t>& out) {
        static Huffman lencode, distcode;
        static bool built = [] {
            short lengths[288];
            int s = 0;
            for (; s < 144; ++s) lengths[s] = 8;
            for (; s < 256; ++s) lengths[s] = 9;
            for (; s < 280; ++s) lengths[s] = 7;
            for (; s < 288; ++s) lengths[s] = 8;
            construct(lencode, lengths, 288);
            for (s = 0; s < 30; ++s) lengths[s] = 5;
            construct(distcode, lengths, 30);
            return true;
        }();
        (void)built;
        codes(out, lencode, distcode);
    }

    void dynamic(std::vector<std::uint8_t>& out) {
        static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int nlen = static_cast<int>(bits(5)) + 257, ndist = static_cast<int>(bits(5)) + 1, ncode = static_cast<int>(bits(4)) + 4;
        if (nlen > 286 || ndist > 30) throw Error("bad counts");
        short lengths[320] = {};
        int index = 0;
        for (; index < ncode; ++index) lengths[order[index]] = static_cast<short>(bits(3));
        Huffman lencode, distcode;
        if (construct(lencode, lengths, 19) != 0) throw Error("incomplete code-length code");
        index = 0;
        while (index < nlen + ndist) {
            int symbol = decode(lencode);
            if (symbol < 16) {
                lengths[index++] = static_cast<short>(symbol);
            } else {
                short len = 0;
                if (symbol == 16) {
                    if (index == 0) throw Error("repeat with no first length");
                    len = lengths[index - 1];
                    symbol = 3 + static_cast<int>(bits(2));
                } else if (symbol == 17) {
                    symbol = 3 + static_cast<int>(bits(3));
                } else {
                    symbol = 11 + static_cast<int>(bits(7));
                }
                if (index + symbol > nlen + ndist) throw Error("too many lengths");
                while (symbol--) lengths[index++] = len;
            }
        }
        if (lengths[256] == 0) throw Error("no end-of-block code");
        int err = construct(lencode, lengths, nlen);
        if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1)) throw Error("bad literal/length code");
        err = construct(distcode, lengths + nlen, ndist);
        if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1)) throw Error("bad distance code");
        codes(out, lencode, distcode);
    }

    const std::uint8_t* m_in;
    std::size_t m_size;
    std::size_t m_maxOut;
    std::size_t m_pos = 0;
    std::uint64_t m_buf = 0;
    int m_count = 0;
};

std::uint32_t le32(const std::uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24);
}
std::uint32_t be32(const std::uint8_t* p) {
    return (std::uint32_t(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

} // namespace

std::optional<std::vector<std::uint8_t>> inflateRaw(const std::uint8_t* data, std::size_t size, std::size_t* consumed, std::size_t maxOut,
                                                    std::string* error) {
    Inflater inf(data, size, maxOut);
    std::vector<std::uint8_t> out;
    std::string err;
    if (!inf.run(out, err)) {
        if (error) *error = err;
        return std::nullopt;
    }
    if (consumed) *consumed = inf.consumed();
    return out;
}

std::uint32_t crc32(const std::uint8_t* data, std::size_t size) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

std::uint32_t adler32(const std::uint8_t* data, std::size_t size) {
    std::uint32_t a = 1, b = 0;
    for (std::size_t i = 0; i < size; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

std::vector<CompressedStream> findCompressed(const std::vector<std::uint8_t>& bytes, JobControl& control, std::size_t maxResults, bool keepData) {
    std::vector<CompressedStream> out;
    const std::size_t n = bytes.size();
    const std::uint8_t* b = bytes.data();
    control.setTotal(n);
    std::size_t skipUntil = 0; // inside a verified stream
    for (std::size_t i = 0; i + 4 <= n && out.size() < maxResults; ++i) {
        if ((i & 0xFFFF) == 0) {
            control.advance(0x10000);
            if (control.cancelled()) break;
        }
        if (i < skipUntil) continue;
        CompressedStream s;
        s.byteOffset = i;
        // gzip: 1F 8B 08 FLG MTIME(4) XFL OS [extra] [name] [comment] [hcrc] deflate CRC32 ISIZE
        if (b[i] == 0x1F && b[i + 1] == 0x8B && b[i + 2] == 0x08 && i + 18 <= n && (b[i + 3] & 0xE0) == 0) {
            const std::uint8_t flg = b[i + 3];
            std::size_t p = i + 10;
            if (flg & 4) {
                if (p + 2 > n) continue;
                p += 2 + (b[p] | (b[p + 1] << 8));
            }
            std::string name;
            if (flg & 8) { // the original file name, zero-terminated
                while (p < n && b[p] && name.size() < 256) name += static_cast<char>(b[p++]);
                while (p < n && b[p]) ++p;
                ++p;
            }
            if (flg & 16) {
                while (p < n && b[p]) ++p;
                ++p;
            }
            if (flg & 2) p += 2;
            std::size_t used = 0;
            if (p < n) {
                if (auto data = inflateRaw(b + p, n - p, &used); data && p + used + 8 <= n) {
                    const bool ok = crc32(data->data(), data->size()) == le32(b + p + used) &&
                                    static_cast<std::uint32_t>(data->size()) == le32(b + p + used + 4);
                    if (ok) {
                        s.format = "gzip";
                        s.compressedBytes = p + used + 8 - i;
                        s.verified = true;
                        s.detail = name.empty() ? std::string() : "name \"" + name + "\"";
                        if (keepData) s.data = std::move(*data);
                        skipUntil = i + s.compressedBytes;
                        out.push_back(std::move(s));
                        continue;
                    }
                }
            }
        }
        // ZIP local file header: PK 03 04, method 8 (deflate) or 0 (stored).
        if (b[i] == 0x50 && b[i + 1] == 0x4B && b[i + 2] == 3 && b[i + 3] == 4 && i + 30 <= n) {
            const unsigned flags = b[i + 6] | (b[i + 7] << 8), method = b[i + 8] | (b[i + 9] << 8);
            const std::uint32_t crc = le32(b + i + 14), csize = le32(b + i + 18), usize = le32(b + i + 22);
            const unsigned nameLen = b[i + 26] | (b[i + 27] << 8), extraLen = b[i + 28] | (b[i + 29] << 8);
            const std::size_t p = i + 30 + nameLen + extraLen;
            const std::string name(reinterpret_cast<const char*>(b + i + 30), std::min<std::size_t>(nameLen, n - i - 30));
            if (method == 8 && p < n) {
                std::size_t used = 0;
                if (auto data = inflateRaw(b + p, n - p, &used)) {
                    const bool descriptor = flags & 8; // sizes and CRC after the data
                    const bool ok = descriptor ? true : crc32(data->data(), data->size()) == crc && data->size() == usize;
                    s.format = "ZIP entry";
                    s.compressedBytes = p + used - i;
                    s.verified = ok && (!descriptor || data->size() > 0);
                    s.detail = "\"" + name + "\"" + (descriptor ? " (CRC after the data, not checked)" : "");
                    if (keepData) s.data = std::move(*data);
                    skipUntil = i + s.compressedBytes;
                    out.push_back(std::move(s));
                    continue;
                }
            } else if (method == 0 && p + csize <= n) {
                s.format = "ZIP entry (stored)";
                s.compressedBytes = 30 + nameLen + extraLen + csize;
                s.verified = crc32(b + p, csize) == crc;
                s.detail = "\"" + name + "\"";
                if (keepData && s.verified) s.data.assign(b + p, b + p + csize);
                out.push_back(std::move(s));
                continue;
            }
        }
        // zlib: CMF FLG (CM = 8, window <= 32K, no preset dictionary, FCHECK) deflate ADLER32
        if ((b[i] & 0x0F) == 8 && (b[i] >> 4) <= 7 && ((b[i] << 8) | b[i + 1]) % 31 == 0 && !(b[i + 1] & 0x20)) {
            std::size_t used = 0;
            if (auto data = inflateRaw(b + i + 2, n - i - 2, &used); data && i + 2 + used + 4 <= n && !data->empty()) {
                if (adler32(data->data(), data->size()) == be32(b + i + 2 + used)) {
                    s.format = "zlib";
                    s.compressedBytes = 2 + used + 4;
                    s.verified = true;
                    if (keepData) s.data = std::move(*data);
                    skipUntil = i + s.compressedBytes;
                    out.push_back(std::move(s));
                    continue;
                }
            }
        }
        // Recognised by the header only.
        auto starts = [&](std::initializer_list<int> sig) {
            if (i + sig.size() > n) return false;
            std::size_t k = 0;
            for (int v : sig)
                if (b[i + k++] != v) return false;
            return true;
        };
        if (starts({0xFD, '7', 'z', 'X', 'Z', 0x00})) s.format = "xz";
        else if (starts({0x28, 0xB5, 0x2F, 0xFD})) s.format = "zstd";
        else if (starts({'B', 'Z', 'h'}) && i + 10 <= n && b[i + 3] >= '1' && b[i + 3] <= '9' && b[i + 4] == 0x31 && b[i + 5] == 0x41 &&
                 b[i + 6] == 0x59 && b[i + 7] == 0x26 && b[i + 8] == 0x53 && b[i + 9] == 0x59)
            s.format = "bzip2";
        else if (starts({0x04, 0x22, 0x4D, 0x18})) s.format = "LZ4 frame";
        else if (starts({'7', 'z', 0xBC, 0xAF, 0x27, 0x1C})) s.format = "7z archive";
        if (!s.format.empty()) out.push_back(std::move(s));
    }
    return out;
}

} // namespace bd
