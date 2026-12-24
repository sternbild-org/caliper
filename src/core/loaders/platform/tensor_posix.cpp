// The range belongs to the storage object. No handle escapes on failure.
#include "core/loaders/tensor_storage.h"
#include "protocol/caliper_codes.gen.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <limits>

namespace caliper_builder {

TensorData::Storage::~Storage() {
    if (map_base) munmap(map_base, map_length);
}

Error TensorData::Storage::read_range(const std::string& path, uint64_t offset, uint64_t nbytes,
                                      const uint8_t*& data) {
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        return Error(caliper_codes::kLoaderIo, "The file could not be opened.", path);
    }
    struct stat st {};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return Error(caliper_codes::kLoaderIo, "The path is not a regular file.", path);
    }
    const uint64_t size = static_cast<uint64_t>(st.st_size);
    if (offset > size || nbytes > size - offset) {
        ::close(fd);
        return Error(caliper_codes::kLoaderTruncated, "The file is shorter than the tensor it should hold.", path);
    }
    if (nbytes > 0) {
        const uint64_t page = static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
        const uint64_t aligned = offset - offset % page;
        const uint64_t length = nbytes + (offset - aligned);
        if (length > std::numeric_limits<std::size_t>::max()) {
            ::close(fd);
            return Error(caliper_codes::kTensorTooLarge, "The tensor is too large to map.", path);
        }
        void* base = mmap(nullptr, static_cast<std::size_t>(length), PROT_READ, MAP_PRIVATE, fd,
                          static_cast<off_t>(aligned));
        if (base == MAP_FAILED) {
            ::close(fd);
            return Error(caliper_codes::kLoaderIo, "The file could not be mapped.", path);
        }
        // mmap needs a page boundary. Release the whole range, including its prefix.
        map_base = base;
        map_length = static_cast<std::size_t>(length);
        data = static_cast<const uint8_t*>(base) + (offset - aligned);
    }
    ::close(fd);
    return {};
}

}  // namespace caliper_builder
