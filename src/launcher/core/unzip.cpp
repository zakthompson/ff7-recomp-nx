// unzip.cpp: the one minizip read loop (zip_read_entries), over a file or over bytes in memory, and ModDownloader's
// unzip (ModDownloader.java:383-399) on top of it.
#include "unzip.hpp"

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>

#include <minizip/unzip.h>

#include "cancel.hpp"
#include "fsutil.hpp"
#include "http.hpp"
#include "mod_downloader.hpp"

namespace ff7l {
namespace {

// minizip's file functions over a buffer (the in-memory overload): the stream is the Mem itself
struct Mem {
    const uint8_t *p;
    uint64_t n, pos;
};
voidpf ZCALLBACK mem_open(voidpf opaque, const void *, int) { return opaque; }
uLong ZCALLBACK mem_read(voidpf, voidpf stream, void *buf, uLong size) {
    Mem *m = (Mem *)stream;
    const uint64_t left = m->pos < m->n ? m->n - m->pos : 0;
    const uLong k = (uLong)(size < left ? size : left);
    std::memcpy(buf, m->p + m->pos, k);
    m->pos += k;
    return k;
}
uLong ZCALLBACK mem_write(voidpf, voidpf, const void *, uLong) { return 0; }
ZPOS64_T ZCALLBACK mem_tell(voidpf, voidpf stream) { return ((Mem *)stream)->pos; }
long ZCALLBACK mem_seek(voidpf, voidpf stream, ZPOS64_T off, int origin) {
    Mem *m = (Mem *)stream;
    uint64_t at;
    switch (origin) {
    case ZLIB_FILEFUNC_SEEK_SET: at = off; break;
    case ZLIB_FILEFUNC_SEEK_CUR: at = m->pos + off; break;
    case ZLIB_FILEFUNC_SEEK_END: at = m->n + off; break;
    default: return -1;
    }
    if (at > m->n) return -1;
    m->pos = at;
    return 0;
}
int ZCALLBACK mem_close(voidpf, voidpf) { return 0; }
int ZCALLBACK mem_error(voidpf, voidpf) { return 0; }

std::string zip_error(int code) {
    switch (code) {
    case UNZ_CRCERROR: return "checksum mismatch";
    case UNZ_BADZIPFILE: return "damaged zip";
    case UNZ_ERRNO: return "read error";
    case UNZ_INTERNALERROR: return "internal error";
    default: return "error " + std::to_string(code);
    }
}

bool read_loop(unzFile uf, const ZipVisit &cb, std::string *err) {
    auto fail = [&](const std::string &why) {
        if (err) *err = why;
        unzClose(uf);
        return false;
    };
    if (!uf) return fail("cannot open the zip archive");
    for (int r = unzGoToFirstFile(uf); r != UNZ_END_OF_LIST_OF_FILE; r = unzGoToNextFile(uf)) {
        if (r != UNZ_OK) return fail("cannot read the zip archive: " + zip_error(r));
        unz_file_info64 info;
        if ((r = unzGetCurrentFileInfo64(uf, &info, nullptr, 0, nullptr, 0, nullptr, 0)) != UNZ_OK)
            return fail("cannot read the zip archive: " + zip_error(r));
        std::string name(info.size_filename, '\0');
        if (info.size_filename &&
            (r = unzGetCurrentFileInfo64(uf, &info, &name[0], (uLong)name.size(), nullptr, 0, nullptr, 0)) != UNZ_OK)
            return fail("cannot read the zip archive: " + zip_error(r));
        for (char &c : name) if (c == '\\') c = '/';
        ZipEntry e{name, !name.empty() && name.back() == '/', info.uncompressed_size};
        if ((r = unzOpenCurrentFile(uf)) != UNZ_OK) return fail("cannot read " + name + " in the zip archive: " + zip_error(r));
        bool bad_read = false;
        const ZipRead read = [&](void *buf, size_t n) -> long {
            const int k = unzReadCurrentFile(uf, buf, (unsigned)(n > (1u << 30) ? (1u << 30) : n));
            if (k < 0) bad_read = true;
            return k;
        };
        const bool go_on = cb(e, read);
        // UNZ_CRCERROR only for an entry read to its end
        r = unzCloseCurrentFile(uf);
        if (!go_on) {
            unzClose(uf);
            return false;
        }
        if (bad_read || r != UNZ_OK) return fail("cannot unpack " + name + ": " + (r != UNZ_OK ? zip_error(r) : "damaged data"));
    }
    unzClose(uf);
    return true;
}

}  // namespace

bool zip_read_entries(const std::string &path, const ZipVisit &cb, std::string *err) {
    return read_loop(unzOpen64(path.c_str()), cb, err);
}

bool zip_read_entries(const std::vector<uint8_t> &bytes, const ZipVisit &cb, std::string *err) {
    Mem m{bytes.data(), bytes.size(), 0};
    zlib_filefunc64_def ff;
    ff.zopen64_file = mem_open;
    ff.zread_file = mem_read;
    ff.zwrite_file = mem_write;
    ff.ztell64_file = mem_tell;
    ff.zseek64_file = mem_seek;
    ff.zclose_file = mem_close;
    ff.zerror_file = mem_error;
    ff.opaque = &m;
    return read_loop(unzOpen2_64("(memory)", &ff), cb, err);
}

// What the zip's files take unpacked, from its directory alone: each in whole clusters of the card (32 KB), and 64 MB,
// as un7z.c counts. 0: it cannot be read (the unpack itself says why).
static uint64_t unpacked_need(const std::string &zip) {
    unzFile uf = unzOpen64(zip.c_str());
    if (!uf) return 0;
    uint64_t need = 64u << 20;
    int r = unzGoToFirstFile(uf);
    for (; r == UNZ_OK; r = unzGoToNextFile(uf)) {
        unz_file_info64 info;
        if ((r = unzGetCurrentFileInfo64(uf, &info, nullptr, 0, nullptr, 0, nullptr, 0)) != UNZ_OK) break;
        if (info.uncompressed_size >= 1ull << 48 || need >= 1ull << 48) { unzClose(uf); return 1ull << 48; }   // a damaged size
        need += (info.uncompressed_size + 32767) / 32768 * 32768;
    }
    unzClose(uf);
    return r == UNZ_END_OF_LIST_OF_FILE ? need : 0;
}

bool unzip_to(const std::string &zip, const std::string &outdir, Transfer *t, std::string *err) {   // :383-399
    std::vector<char> buf(1 << 16);
    std::string why;
    auto stop = [&]() { return (t && t->cancel) || shutdown_requested(); };
    // everything unpacks before the archive is deleted: check the room first (0: unknown, not checked)
    const uint64_t need = unpacked_need(zip), free = need ? free_space(outdir) : 0;
    if (free != 0 && free < need) {
        char d[160];
        std::snprintf(d, sizeof d, "not enough free space: unpacking this mod needs %.1f GB, %.1f GB free", (double)need / 1073741824.0, (double)free / 1073741824.0);
        if (err) *err = d;
        return false;
    }
    const bool ok = zip_read_entries(zip, [&](const ZipEntry &e, const ZipRead &read) {
        if (stop()) { why = ModDownloader::CANCELLED; return false; }
        std::string out;
        try {
            out = ModDownloader::target(outdir, e.path);
        } catch (const DlError &x) {
            why = x.what();
            return false;
        }
        if (e.dir) { make_dirs(out); return true; }
        make_dirs(out.substr(0, out.find_last_of('/')));
        if (needs_big_file(e.size)) create_big_file(out);   // an entry past FAT32's 4 GB: a big file on the Switch
        FILE *f = std::fopen(out.c_str(), "wb");
        if (!f) { why = "cannot write " + out + ": " + strerror(errno); return false; }
        bool good = true;
        for (;;) {
            if (stop()) { why = ModDownloader::CANCELLED; good = false; break; }
            const long n = read(buf.data(), buf.size());
            if (n < 0) { why = "cannot unpack " + e.path + ": damaged data"; good = false; break; }
            if (n == 0) break;
            if (std::fwrite(buf.data(), 1, (size_t)n, f) != (size_t)n) { why = "cannot write " + out + ": " + strerror(errno); good = false; break; }
        }
        if (std::fclose(f) != 0 && good) { why = "cannot write " + out + ": " + strerror(errno); good = false; }
        return good;
    }, err);
    if (!ok && !why.empty() && err) *err = why;
    return ok;
}

}  // namespace ff7l
