# Моменты: сжатие и распаковка на ходу. Было три копии по 270 МБ в памяти и остановка игры на полсекунды.
import sys
from pathlib import Path
root = Path(sys.argv[1]) / 'src'


def add(path, old, new, count=1):
    t = path.read_text(encoding='utf-8')
    if new.strip() in t:
        return
    if t.count(old) != count:
        raise SystemExit(f'{path}: {t.count(old)} x {old[:60]!r}')
    path.write_text(t.replace(old, new), encoding='utf-8', newline='\n')


h = root / 'common/zstd_compression.h'
t = h.read_text(encoding='utf-8')
if 'MakeZSTDWriter' not in t:
    k = t.index('namespace Common::Compression {') + len('namespace Common::Compression {')
    t = t[:k] + '''

/// A stream buffer that compresses what is written to it and appends the result to out.
/// The frame is finished when the buffer is destroyed.
std::unique_ptr<std::streambuf> MakeZSTDWriter(std::vector<u8>& out, s32 compression_level);

/// A stream buffer that reads the decompressed contents of source, which must outlive it.
std::unique_ptr<std::streambuf> MakeZSTDReader(std::span<const u8> source);
''' + t[k:]
    t = t.replace('#include <span>', '#include <memory>\n#include <span>\n#include <streambuf>', 1)
    h.write_text(t, encoding='utf-8', newline='\n')

c = root / 'common/zstd_compression.cpp'
t = c.read_text(encoding='utf-8')
if 'MakeZSTDWriter' not in t:
    k = t.index('namespace Common::Compression {') + len('namespace Common::Compression {')
    t = t[:k] + '''

namespace {

class ZSTDWriter final : public std::streambuf {
public:
    ZSTDWriter(std::vector<u8>& out_, s32 level) : out(out_), cctx(ZSTD_createCCtx()) {
        ZSTD_CCtx_setParameter(cctx, ZSTD_c_compressionLevel, level);
        setp(small.data(), small.data() + small.size());
    }
    ~ZSTDWriter() override {
        FlushSmall(ZSTD_e_end);
        ZSTD_freeCCtx(cctx);
    }

protected:
    std::streamsize xsputn(const char* data, std::streamsize size) override {
        if (size <= epptr() - pptr()) {
            std::memcpy(pptr(), data, static_cast<std::size_t>(size));
            pbump(static_cast<int>(size));
            return size;
        }
        FlushSmall(ZSTD_e_continue);
        Feed(data, static_cast<std::size_t>(size), ZSTD_e_continue);
        return size;
    }
    int_type overflow(int_type ch) override {
        FlushSmall(ZSTD_e_continue);
        if (ch != traits_type::eof()) {
            *pptr() = static_cast<char>(ch);
            pbump(1);
        }
        return 0;
    }
    int sync() override {
        return 0;
    }

private:
    void FlushSmall(ZSTD_EndDirective mode) {
        Feed(pbase(), static_cast<std::size_t>(pptr() - pbase()), mode);
        setp(small.data(), small.data() + small.size());
    }
    void Feed(const char* data, std::size_t size, ZSTD_EndDirective mode) {
        ZSTD_inBuffer in{data, size, 0};
        for (;;) {
            ZSTD_outBuffer part{chunk.data(), chunk.size(), 0};
            const std::size_t left = ZSTD_compressStream2(cctx, &part, &in, mode);
            out.insert(out.end(), chunk.data(), chunk.data() + part.pos);
            if (ZSTD_isError(left)) {
                LOG_ERROR(Common, "Error compressing ZSTD stream: {}", ZSTD_getErrorName(left));
                return;
            }
            if (mode == ZSTD_e_end ? left == 0 : in.pos == in.size) {
                return;
            }
        }
    }

    std::vector<u8>& out;
    ZSTD_CCtx* cctx;
    std::array<char, 1 << 16> small;
    std::array<u8, 1 << 17> chunk;
};

class ZSTDReader final : public std::streambuf {
public:
    explicit ZSTDReader(std::span<const u8> source)
        : in{source.data(), source.size(), 0}, dctx(ZSTD_createDCtx()) {}
    ~ZSTDReader() override {
        ZSTD_freeDCtx(dctx);
    }

protected:
    std::streamsize xsgetn(char* data, std::streamsize size) override {
        std::streamsize done = std::min<std::streamsize>(size, egptr() - gptr());
        std::memcpy(data, gptr(), static_cast<std::size_t>(done));
        gbump(static_cast<int>(done));
        while (done < size) {
            const std::size_t got = Pull(data + done, static_cast<std::size_t>(size - done));
            if (got == 0) {
                break;
            }
            done += static_cast<std::streamsize>(got);
        }
        return done;
    }
    int_type underflow() override {
        const std::size_t got = Pull(small.data(), small.size());
        setg(small.data(), small.data(), small.data() + got);
        return got ? traits_type::to_int_type(small[0]) : traits_type::eof();
    }

private:
    std::size_t Pull(char* data, std::size_t size) {
        ZSTD_outBuffer part{data, size, 0};
        while (part.pos == 0) {
            const std::size_t left = ZSTD_decompressStream(dctx, &part, &in);
            if (ZSTD_isError(left)) {
                LOG_ERROR(Common, "Error decompressing ZSTD stream: {}", ZSTD_getErrorName(left));
                return 0;
            }
            if (part.pos == 0 && in.pos == in.size) {
                return 0;
            }
        }
        return part.pos;
    }

    ZSTD_inBuffer in;
    ZSTD_DCtx* dctx;
    std::array<char, 1 << 16> small;
};

} // namespace

std::unique_ptr<std::streambuf> MakeZSTDWriter(std::vector<u8>& out, s32 compression_level) {
    return std::make_unique<ZSTDWriter>(out, compression_level);
}

std::unique_ptr<std::streambuf> MakeZSTDReader(std::span<const u8> source) {
    return std::make_unique<ZSTDReader>(source);
}
''' + t[k:]
    t = t.replace('#include <algorithm>', '#include <algorithm>\n#include <array>\n#include <cstring>', 1) if '#include <algorithm>' in t else '#include <algorithm>\n#include <array>\n#include <cstring>\n' + t
    c.write_text(t, encoding='utf-8', newline='\n')

s = root / 'core/savestate.cpp'
t = s.read_text(encoding='utf-8')
i = t.index('std::vector<u8> System::SaveStateBuffer() const {')
head, tail = t[:i], t[i:]
if 'MakeZSTDWriter' not in tail:
    a = tail.index('    std::ostringstream sstream'); b = tail.index('    CSTHeader header{};')
    tail = tail[:a] + tail[b:]
    a = tail.index('    std::vector<u8> result((u8*)&header'); b = tail.index('    return result;')
    tail = tail[:a] + '''    std::vector<u8> result((u8*)&header, (u8*)&header + sizeof(header));
    result.reserve(32 * 1024 * 1024);
    {
        const auto sink = Common::Compression::MakeZSTDWriter(result, 1);
        std::ostream stream{sink.get()};
        oarchive oa{stream};
        oa&* this;
    }

''' + tail[b:]
    a = tail.index('    std::vector<u8> state(buffer.begin()'); b = tail.index('    // Deserialize', a)
    tail = tail[:a] + '''    const auto source = Common::Compression::MakeZSTDReader(
        std::span<const u8>{buffer}.subspan(sizeof(CSTHeader)));
    std::istream sstream{source.get()};

''' + tail[b:]
    s.write_text(head + tail, encoding='utf-8', newline='\n')
