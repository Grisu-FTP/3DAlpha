#include "core/io/posix_file_system.hpp"

#include <atomic>
#include <cerrno>
#include <cstdio>  // rename
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mc::io {

namespace {

// **The last I/O failure, as `step * 1000 + errno`**, written wherever a call
// that matters to a save fails -- including the region files' positional I/O,
// which has no `PosixFileSystem` to hang it on. See `FileSystem::lastWriteError`.
// 1 open, 2 write, 3 fsync, 4 close, 5 rename, 6 mkdir, 7 open a region, 8 a
// region write, 9 a region flush.
std::atomic<int> gLastIoError{0};

// **The seek path is compiled everywhere** and chosen at run time on a host, so
// a test can drive the code the console runs. On the consoles it is the only one
// there is.
std::atomic<bool> gForceSeekIo{false};
// ...and, with it, a host that behaves like the Wii U's: `lseek` past the end of
// the file is refused with EINVAL instead of extending it.
std::atomic<bool> gStrictSeek{false};

void noteIoError(int code) { gLastIoError.store(code); }

}  // namespace

int PosixFileSystem::lastWriteError() const { return gLastIoError.load(); }

void PosixFileSystem::forceSeekIoForTests(bool force, bool strict)
{
    gForceSeekIo.store(force);
    gStrictSeek.store(force && strict);
}
namespace {

// Suffix for the temporary an atomic write goes through. It sits next to the
// target so the rename stays within one filesystem.
constexpr char kTempSuffix[] = ".tmp";

// EINTR is not a failure, just an interruption; every raw descriptor loop has
// to retry rather than treat it as an error.
bool readExactly(int fd, u8* dst, usize count)
{
    usize done = 0;
    while (done < count) {
        const ssize_t n = ::read(fd, dst + done, count - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (n == 0) {
            return false;  // shorter than fstat claimed
        }
        done += usize(n);
    }
    return true;
}

bool writeExactly(int fd, const u8* src, usize count)
{
    usize done = 0;
    while (done < count) {
        const ssize_t n = ::write(fd, src + done, count - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        done += usize(n);
    }
    return true;
}

// Positional reads and writes on one descriptor.
//
// **Two implementations, because devkitPro's newlib has no pread/pwrite** --
// devkitARM's for the 3DS and devkitPPC's for the Wii U alike.
// Where they exist they are the right primitive: one call, no seek state, and
// nothing to get wrong if a handle is ever shared. Where they do not, the
// fallback is an explicit seek followed by the ordinary loop.
//
// The fallback costs nothing on the console it is for. libctru's devoptab
// `lseek` for SEEK_SET is arithmetic on a struct in the application's own
// memory -- no IPC at all -- and `read` then hands the stored offset to
// `FSFILE_Read`, which takes a u64 offset of its own. So a positional read is
// one round trip either way; only SEEK_END would cost a second, and nothing
// here seeks that way. See docs/3ds-performance.md.
#if defined(__3DS__) || defined(__WIIU__) || defined(__SWITCH__)
#define MC_POSITIONAL_IO_VIA_SEEK 1
#else
#define MC_POSITIONAL_IO_VIA_SEEK 0
#endif


class PosixRandomAccessFile final : public RandomAccessFile {
public:
    explicit PosixRandomAccessFile(int fd) : fd_(fd) {}

    ~PosixRandomAccessFile() override
    {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    bool readAt(u64 offset, ByteSpan out) override
    {
#if !MC_POSITIONAL_IO_VIA_SEEK
        if (!gForceSeekIo.load()) {
            usize done = 0;
            while (done < out.size()) {
                const ssize_t n =
                    ::pread(fd_, out.data() + done, out.size() - done, off_t(offset + done));
                if (n < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    return false;
                }
                if (n == 0) {
                    return false;  // the file ends before the caller's range does
                }
                done += usize(n);
            }
            return true;
        }
#endif
        if (!seekTo(offset)) {
            return false;
        }
        return readExactly(fd_, out.data(), out.size());
    }

    bool writeAt(u64 offset, ConstByteSpan data) override
    {
#if !MC_POSITIONAL_IO_VIA_SEEK
        if (!gForceSeekIo.load()) {
            usize done = 0;
            while (done < data.size()) {
                const ssize_t n =
                    ::pwrite(fd_, data.data() + done, data.size() - done, off_t(offset + done));
                if (n < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    noteIoError(8000 + errno);
                    return false;
                }
                if (n == 0) {
                    return false;
                }
                done += usize(n);
            }
            return true;
        }
#endif
        // **A file system that will not seek past the end gets the gap written.**
        // The region container writes past the end of its file all the time -- a
        // new region's directory sits two sectors in, a chunk's payload lands
        // beyond a header that has not been written yet -- and this used to
        // lean on `lseek` past EOF extending the file with a hole, "which FAT
        // fills with zeroes". That is true of libctru and not of the Wii U: its
        // `lseek` refuses an offset beyond the size with EINVAL, so a new region
        // could not even be created and a payload beyond the end could not be
        // written -- on the console, every column of every region the player
        // had not already been in, refused. Writing the zeroes ourselves is what
        // the hole was going to be anyway.
        if (!extendTo(offset)) {
            return false;
        }
        if (!seekTo(offset)) {
            noteIoError(8000 + errno);
            return false;
        }
        if (!writeExactly(fd_, data.data(), data.size())) {
            noteIoError(8000 + errno);
            return false;
        }
        return true;
    }

    bool size(u64* out) override
    {
        struct stat info;
        if (::fstat(fd_, &info) != 0 || info.st_size < 0) {
            return false;
        }
        *out = u64(info.st_size);
        return true;
    }

    bool flush() override
    {
        if (::fsync(fd_) == 0) {
            return true;
        }
        // The same allowance `writeFileAtomic` makes: a driver that does not
        // implement fsync still wrote the data.
        const int err = errno;
        if (err == ENOSYS || err == EINVAL || err == ENOTSUP) {
            return true;
        }
        noteIoError(9000 + err);
        return false;
    }

private:
    // Zero-fills from the current end of the file up to `offset`, when it is
    // beyond it. See `writeAt`.
    bool extendTo(u64 offset)
    {
        u64 end = 0;
        if (!size(&end)) {
            noteIoError(8000 + errno);
            return false;
        }
        if (offset <= end) {
            return true;
        }
        if (!seekTo(end)) {
            noteIoError(8000 + errno);
            return false;
        }
        static const u8 kZeros[4096] = {};
        u64 left = offset - end;
        while (left > 0) {
            const usize step = left < sizeof(kZeros) ? usize(left) : sizeof(kZeros);
            if (!writeExactly(fd_, kZeros, step)) {
                noteIoError(8000 + errno);
                return false;
            }
            left -= step;
        }
        return true;
    }

    bool seekTo(u64 offset)
    {
        // off_t is 64-bit here, but the cast is checked rather than assumed:
        // an offset that does not survive it would land somewhere else in the
        // file, which is worse than failing.
        const off_t target = off_t(offset);
        if (target < 0 || u64(target) != offset) {
            return false;
        }
        if (gStrictSeek.load()) {
            struct stat info;
            if (::fstat(fd_, &info) != 0 || target > info.st_size) {
                errno = EINVAL;
                return false;
            }
        }
        return ::lseek(fd_, target, SEEK_SET) == target;
    }

    int fd_ = -1;
};

bool buildTempPath(const char* path, char* out, usize outSize)
{
    const usize length = std::strlen(path);
    if (length + sizeof(kTempSuffix) > outSize) {
        return false;
    }
    std::memcpy(out, path, length);
    std::memcpy(out + length, kTempSuffix, sizeof(kTempSuffix));
    return true;
}

}  // namespace

bool PosixFileSystem::readFile(const char* path, std::vector<u8>* out, usize maxSize)
{
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0) {
        return false;
    }

    struct stat info;
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size < 0 || usize(info.st_size) > maxSize) {
        ::close(fd);
        return false;
    }

    const usize size = usize(info.st_size);
    const usize base = out->size();
    out->resize(base + size);
    const bool ok = size == 0 || readExactly(fd, out->data() + base, size);
    ::close(fd);

    if (!ok) {
        out->resize(base);
    }
    return ok;
}

bool PosixFileSystem::writeFileAtomic(const char* path, ConstByteSpan data)
{
    char temp[1024];
    if (!buildTempPath(path, temp, sizeof(temp))) {
        return false;
    }

    const int fd = ::open(temp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        noteIoError(1000 + errno);
        return false;
    }

    bool ok = data.empty() || writeExactly(fd, data.data(), data.size());
    if (!ok) {
        noteIoError(2000 + errno);
    }
    // Without this the rename can land before the data does, which on a
    // console that loses power mid-save produces an empty file with a valid
    // name -- worse than either outcome the rename is supposed to guarantee.
    if (ok && ::fsync(fd) != 0) {
        // **A file system that cannot sync is not a file system that cannot
        // write.** A console's SD driver is free to answer ENOSYS or EINVAL for
        // a call it does not implement, and treating that as a failed write
        // refuses every file on the card -- the data is there and closing the
        // file hands it over. Anything else (EIO, ENOSPC) is a real failure.
        const int err = errno;
        if (err != ENOSYS && err != EINVAL && err != ENOTSUP) {
            noteIoError(3000 + err);
            ok = false;
        }
    }
    if (::close(fd) != 0) {
        if (ok) {
            noteIoError(4000 + errno);
        }
        ok = false;
    }

    if (ok && std::rename(temp, path) != 0) {
        // POSIX rename replaces atomically. FAT does not, and devkitARM's
        // implementation refuses when the target exists, so fall back to
        // remove-then-rename there. The window this opens is real but only on
        // the platform that never had an atomic replace to begin with.
        ok = (::unlink(path) == 0 || errno == ENOENT) && std::rename(temp, path) == 0;
        if (!ok) {
            noteIoError(5000 + errno);
        }
    }

    if (!ok) {
        ::unlink(temp);
    }
    return ok;
}

bool PosixFileSystem::exists(const char* path)
{
    struct stat info;
    return ::stat(path, &info) == 0;
}

bool PosixFileSystem::isDirectory(const char* path)
{
    struct stat info;
    return ::stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

bool PosixFileSystem::fileSize(const char* path, usize* out)
{
    struct stat info;
    if (::stat(path, &info) != 0 || S_ISDIR(info.st_mode)) {
        return false;
    }
    *out = usize(info.st_size);
    return true;
}

bool PosixFileSystem::makeDirectories(const char* path)
{
    char buffer[1024];
    const usize length = std::strlen(path);
    if (length + 1 > sizeof(buffer)) {
        return false;
    }
    std::memcpy(buffer, path, length + 1);

    // Skip the root, which always exists: a device prefix ("sdmc:") and any
    // slashes after it. They are not ours to create, and trying is not
    // harmless. libctru resolves a bare "sdmc:" to the working directory. That
    // is the launch folder under the homebrew launcher, so mkdir fails with
    // EEXIST. A CIA has no launch path, so the working directory is the SD
    // root itself, and creating that fails with an error that is not EEXIST.
    usize start = 0;
    const char* colon = std::strchr(buffer, ':');
    const char* slash = std::strchr(buffer, '/');
    if (colon != nullptr && (slash == nullptr || colon < slash)) {
        start = usize(colon - buffer) + 1;
    }
    while (buffer[start] == '/') {
        ++start;
    }
    if (buffer[start] == '\0') {
        return true;  // the root itself, which is nobody's to make
    }

    // Walk the components, creating each in turn.
    for (usize i = start + 1; i <= length; ++i) {
        if (buffer[i] != '/' && buffer[i] != '\0') {
            continue;
        }
        if (buffer[i - 1] == '/') {
            continue;  // an empty component from a doubled or trailing slash
        }
        const char saved = buffer[i];
        buffer[i] = '\0';
        // **A component that will not be made is not a failure; only the last
        // one is.** EEXIST is all POSIX promises for a directory that is
        // already there, and a console's mount points answer neither that nor
        // anything else usefully: wut's devoptab returns EIO for `mkdir` on
        // `fs:/vol` and, *on hardware*, ENOENT for `stat` on it -- `/vol` is
        // where volumes are mounted rather than a directory that exists. Cemu
        // answers stat for it, which is why this only ever failed on a
        // console, and it failed at the first component of every path on the
        // card: no world could be created and no pack could be extracted.
        //
        // So each component is attempted and its answer ignored; what decides
        // is whether the whole path is a directory once the walk is done.
        ::mkdir(buffer, 0777);
        buffer[i] = saved;
    }

    struct stat info;
    if (::stat(path, &info) == 0 && S_ISDIR(info.st_mode)) {
        return true;
    }
    noteIoError(6000 + errno);
    return false;
}

bool PosixFileSystem::removeFile(const char* path)
{
    return ::unlink(path) == 0 || errno == ENOENT;
}

bool PosixFileSystem::removeDirectory(const char* path)
{
    // ENOENT is success for the same reason it is in removeFile: the caller
    // asked for the directory to be gone, and it is.
    return ::rmdir(path) == 0 || errno == ENOENT;
}

bool PosixFileSystem::listDirectory(const char* path, void* context, DirVisitor visit)
{
    DIR* dir = ::opendir(path);
    if (dir == nullptr) {
        return false;
    }

    char child[1024];
    const usize prefixLength = std::strlen(path);

    while (const struct dirent* entry = ::readdir(dir)) {
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        DirEntry out;
        const usize nameLength = std::strlen(entry->d_name);
        if (nameLength + 1 > sizeof(out.name)) {
            continue;  // longer than FAT can name; not ours
        }
        std::memcpy(out.name, entry->d_name, nameLength + 1);

        if (entry->d_type == DT_DIR) {
            out.isDirectory = true;
        } else if (entry->d_type == DT_UNKNOWN) {
            // Some filesystems do not fill d_type in. Paying for a stat is the
            // only way to find out, so it happens here and not for every entry.
            out.isDirectory = false;
            if (prefixLength + 1 + nameLength + 1 <= sizeof(child)) {
                std::memcpy(child, path, prefixLength);
                child[prefixLength] = '/';
                std::memcpy(child + prefixLength + 1, entry->d_name, nameLength + 1);
                out.isDirectory = isDirectory(child);
            }
        } else {
            out.isDirectory = false;
        }

        if (!visit(context, out)) {
            break;
        }
    }

    ::closedir(dir);
    return true;
}

std::unique_ptr<RandomAccessFile> PosixFileSystem::openRandomAccess(const char* path,
                                                                   bool create)
{
    const int flags = O_RDWR | (create ? O_CREAT : 0);
    const int fd = ::open(path, flags, 0666);
    if (fd < 0) {
        noteIoError(7000 + errno);
        return nullptr;
    }
    return std::unique_ptr<RandomAccessFile>(new PosixRandomAccessFile(fd));
}

bool PosixFileSystem::rename(const char* from, const char* to)
{
    if (std::rename(from, to) == 0) {
        return true;
    }

    // **The source has to exist before the target is cleared.** Without this
    // check a rename that failed for any other reason -- a missing source most
    // of all -- would unlink the target, fail again, and return false having
    // destroyed the very file it was asked to replace. `writeFileAtomic` gets
    // away with the same shape because it has just written its temporary and
    // knows it is there; a general-purpose rename knows nothing of the sort.
    //
    // Checked by probing rather than by reading errno, because the errno
    // devkitARM reports for a target that is in the way is not something this
    // side can verify. A probe is right whatever it turns out to be, and it
    // only ever runs on the failure path.
    if (!exists(from)) {
        return false;
    }

    // The same FAT caveat writeFileAtomic carries: devkitARM's rename refuses
    // when the target exists, where POSIX would have replaced it. Only a file
    // can be cleared this way -- unlink on a directory fails, and a caller
    // moving a directory over another one has to remove that one itself.
    if (::unlink(to) != 0 && errno != ENOENT) {
        return false;
    }
    return std::rename(from, to) == 0;
}

}  // namespace mc::io
