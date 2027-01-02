#include <HalStorage.h>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>

HalStorage HalStorage::instance;

HalStorage::HalStorage() = default;

void HalStorage::setRoot(const std::string& root) {
  root_ = root;
  while (root_.size() > 1 && root_.back() == '/') root_.pop_back();
}

std::string HalStorage::hostPath(const std::string& path) const {
  if (path.empty()) return root_ + "/";
  // Already a host path (e.g. returned by directory iteration): keep as-is.
  if (!root_.empty() && path.compare(0, root_.size(), root_) == 0 &&
      (path.size() == root_.size() || path[root_.size()] == '/'))
    return path;
  if (path[0] == '/') return root_ + path;
  return root_ + "/" + path;
}

namespace {
std::mutex g_storageMutex;

bool mkdirs(const std::string& path) {
  if (path.empty()) return false;
  std::string cur;
  size_t i = 0;
  if (path[0] == '/') {
    cur = "/";
    i = 1;
  }
  while (i <= path.size()) {
    size_t slash = path.find('/', i);
    std::string part = path.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
    if (!part.empty()) {
      if (!cur.empty() && cur.back() != '/') cur += '/';
      cur += part;
      if (::mkdir(cur.c_str(), 0777) != 0) {
        if (errno != EEXIST) return false;
        // A stale zero-byte regular file in place of a directory (left behind
        // by an older build of this HAL, e.g. /fonts): heal it into a directory.
        struct stat st;
        if (::stat(cur.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 0) {
          if (::unlink(cur.c_str()) != 0) return false;
          if (::mkdir(cur.c_str(), 0777) != 0 && errno != EEXIST) return false;
        }
      }
    }
    if (slash == std::string::npos) break;
    i = slash + 1;
  }
  return true;
}

std::string parentDir(const std::string& path) {
  size_t p = path.find_last_of('/');
  if (p == std::string::npos) return ".";
  if (p == 0) return "/";
  return path.substr(0, p);
}

std::string baseName(const std::string& path) {
  size_t p = path.find_last_of('/');
  return p == std::string::npos ? path : path.substr(p + 1);
}
}  // namespace

bool HalStorage::begin() {
  if (root_.empty()) return false;
  return mkdirs(root_);
}

uint64_t HalStorage::sdTotalBytes() {
  struct statvfs st;
  if (statvfs(root_.c_str(), &st) != 0) return 0;
  return static_cast<uint64_t>(st.f_blocks) * st.f_frsize;
}

bool HalStorage::sdUsedBytes(uint64_t& usedBytes) {
  struct statvfs st;
  if (statvfs(root_.c_str(), &st) != 0) return false;
  usedBytes = static_cast<uint64_t>(st.f_blocks - st.f_bfree) * st.f_frsize;
  return true;
}

String HalStorage::readFile(const char* path) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  FILE* f = std::fopen(hostPath(path ? path : "").c_str(), "rb");
  if (!f) return String();
  std::string out;
  char buf[4096];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
  std::fclose(f);
  return String(out);
}

bool HalStorage::readFileToStream(const char* path, Print& out, size_t chunkSize) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  FILE* f = std::fopen(hostPath(path ? path : "").c_str(), "rb");
  if (!f) return false;
  if (chunkSize == 0) chunkSize = 256;
  std::vector<char> buf(chunkSize);
  size_t n;
  bool ok = true;
  while ((n = std::fread(buf.data(), 1, chunkSize, f)) > 0) {
    if (out.write(reinterpret_cast<const uint8_t*>(buf.data()), n) != n) {
      ok = false;
      break;
    }
  }
  std::fclose(f);
  return ok;
}

bool HalStorage::readFileToString(const char* moduleName, const std::string& path, size_t cap, std::string& out) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  struct stat st;
  const std::string hp = hostPath(path);
  if (::stat(hp.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
  if (st.st_size <= 0 || static_cast<size_t>(st.st_size) > cap) return false;
  FILE* f = std::fopen(hp.c_str(), "rb");
  if (!f) return false;
  std::string data(static_cast<size_t>(st.st_size), '\0');
  size_t got = std::fread(data.data(), 1, data.size(), f);
  std::fclose(f);
  if (got != data.size()) return false;
  out.swap(data);
  return true;
}

bool HalStorage::writeFile(const char* path, const String& content) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  const std::string hp = hostPath(path ? path : "");
  mkdirs(parentDir(hp));
  FILE* f = std::fopen(hp.c_str(), "wb");
  if (!f) return false;
  const size_t n = content.length();
  const bool ok = n == 0 || std::fwrite(content.c_str(), 1, n, f) == n;
  std::fclose(f);
  return ok;
}

bool HalStorage::ensureDirectoryExists(const char* path) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  const std::string hp = hostPath(path ? path : "");
  return mkdirs(hp) || ::access(hp.c_str(), F_OK) == 0;
}

bool HalStorage::mkdir(const char* path, const bool) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  return mkdirs(hostPath(path ? path : ""));
}

bool HalStorage::exists(const char* path) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  struct stat st;
  return ::stat(hostPath(path ? path : "").c_str(), &st) == 0;
}

bool HalStorage::remove(const char* path) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  return ::unlink(hostPath(path ? path : "").c_str()) == 0;
}

bool HalStorage::rename(const char* oldPath, const char* newPath) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  return ::rename(hostPath(oldPath ? oldPath : "").c_str(), hostPath(newPath ? newPath : "").c_str()) == 0;
}

bool HalStorage::replaceFile(const char* tmpPath, const char* path) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  return ::rename(hostPath(tmpPath ? tmpPath : "").c_str(), hostPath(path ? path : "").c_str()) == 0;
}

bool HalStorage::rmdir(const char* path) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  return ::rmdir(hostPath(path ? path : "").c_str()) == 0;
}

namespace {
// SDCardManager::removeDir() deletes a directory and all of its contents; the
// web font delete (FontInstaller::deleteFamily), cache clearing and WebDAV
// DELETE rely on that. POSIX rmdir() alone only removes an empty directory.
bool removeTree(const std::string& path) {
  struct stat st;
  if (::lstat(path.c_str(), &st) != 0) return false;
  if (!S_ISDIR(st.st_mode)) return ::unlink(path.c_str()) == 0;
  DIR* d = ::opendir(path.c_str());
  if (!d) return false;
  bool ok = true;
  struct dirent* ent;
  while ((ent = ::readdir(d)) != nullptr) {
    if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
    if (!removeTree(path + "/" + ent->d_name)) ok = false;
  }
  ::closedir(d);
  if (::rmdir(path.c_str()) != 0) ok = false;
  return ok;
}
}  // namespace

bool HalStorage::removeDir(const char* path) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  // Never let a firmware "/" or "." path map onto the storage root itself.
  const std::string fw = path ? path : "";
  if (fw.empty() || fw == "/" || fw == "." || fw == "..") return false;
  const std::string hp = hostPath(fw);
  if (hp.empty() || hp == "/" || hp == root_ || hp == root_ + "/") return false;
  return removeTree(hp);
}

namespace {
struct FileImpl {
  FILE* f = nullptr;
  DIR* dir = nullptr;
  std::string dirPath;
  std::string name;  // firmware path the file was opened with
  bool isDir = false;
  size_t dirIndex = 0;
  uint32_t mtime = 0;  // FAT-style last write time in Unix seconds
};
}  // namespace

class HalFile::Impl : public FileImpl {};

HalFile::HalFile() = default;
HalFile::HalFile(std::unique_ptr<Impl> i) : impl(std::move(i)) {}
HalFile::HalFile(HalFile&&) noexcept = default;
HalFile& HalFile::operator=(HalFile&&) noexcept = default;
HalFile::~HalFile() { close(); }

HalFile HalStorage::open(const char* path, const oflag_t oflag) {
  std::lock_guard<std::mutex> lock(g_storageMutex);
  auto impl = std::make_unique<HalFile::Impl>();
  const std::string hp = hostPath(path ? path : "");
  const std::string fwName = (!root_.empty() && path && hp.size() > root_.size() && hp.compare(0, root_.size(), root_) == 0)
                                 ? hp.substr(root_.size())
                                 : std::string(path ? path : "");
  struct stat st;
  if (::stat(hp.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
    impl->dirPath = hp;
    impl->name = fwName;
    impl->isDir = true;
    impl->dirIndex = 0;
    impl->mtime = st.st_mtime > 0 ? static_cast<uint32_t>(st.st_mtime) : 0;
    return HalFile(std::move(impl));
  }
  // SdFat semantics, as used by the firmware: openFileForWrite() is
  // O_RDWR|O_CREAT|O_TRUNC, i.e. an update stream that can be read back while
  // being written (the section builder reads pages it just wrote). Map the
  // SdFat flags onto the matching stdio modes.
  const bool readWrite = (oflag & O_RDWR) == O_RDWR;
  const bool readOnly = (oflag & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC)) == 0;
  const bool append = (oflag & O_APPEND) != 0;
  const bool trunc = (oflag & O_TRUNC) != 0;
  const bool create = (oflag & O_CREAT) != 0 || trunc;
  const bool existed = ::stat(hp.c_str(), &st) == 0 && S_ISREG(st.st_mode);
  const char* mode;
  if (readOnly)
    mode = "rb";
  else if (append && !trunc)
    mode = readWrite ? "a+b" : "ab";
  else if (trunc)
    mode = readWrite ? "w+b" : "wb";
  else if (!create && !existed)
    return HalFile();  // SdFat: opening a missing file without O_CREAT fails (never creates it)
  else
    mode = readWrite || existed ? "r+b" : "wb";
  if (create || mode[0] != 'r') mkdirs(parentDir(hp));
  impl->f = std::fopen(hp.c_str(), mode);
  if (!impl->f && readWrite && create && !existed) {
    // r+b on a file that does not exist yet: create it as an update stream.
    impl->f = std::fopen(hp.c_str(), "w+b");
  }
  if (!impl->f) return HalFile();
  impl->name = fwName;
  if (::stat(hp.c_str(), &st) == 0 && st.st_mtime > 0) impl->mtime = static_cast<uint32_t>(st.st_mtime);
  return HalFile(std::move(impl));
}

bool HalStorage::openFileForRead(const char* moduleName, const char* path, HalFile& file) {
  file = open(path, O_RDONLY);
  return file.isOpen();
}
bool HalStorage::openFileForRead(const char* moduleName, const std::string& path, HalFile& file) {
  return openFileForRead(moduleName, path.c_str(), file);
}
bool HalStorage::openFileForWrite(const char* moduleName, const char* path, HalFile& file) {
  file = open(path, O_RDWR | O_CREAT | O_TRUNC);
  return file.isOpen();
}
bool HalStorage::openFileForWrite(const char* moduleName, const std::string& path, HalFile& file) {
  return openFileForWrite(moduleName, path.c_str(), file);
}
bool HalStorage::openFileForWrite(const char* moduleName, const String& path, HalFile& file) {
  return openFileForWrite(moduleName, path.c_str(), file);
}
bool HalStorage::openFileForWrite(const char* moduleName, const char* path, bool truncate, HalFile& file) {
  file = open(path, truncate ? (O_RDWR | O_CREAT | O_TRUNC) : (O_RDWR | O_CREAT | O_APPEND));
  return file.isOpen();
}

void HalFile::flush() {
  if (impl && impl->f) std::fflush(impl->f);
}
size_t HalFile::getName(char* name, size_t len) {
  if (!impl || !name || len == 0) return 0;
  const std::string base = baseName(impl->name);
  const size_t n = std::min(base.size(), len - 1);
  std::memcpy(name, base.data(), n);
  name[n] = 0;
  return n;
}
String HalFile::name() const { return impl ? String(baseName(impl->name)) : String(); }
const std::string& HalFile::path() const {
  static const std::string kEmpty;
  return impl ? impl->name : kEmpty;
}
size_t HalFile::size() { return fileSize(); }
size_t HalFile::fileSize() {
  if (!impl || !impl->f) return 0;
  const long cur = std::ftell(impl->f);
  std::fseek(impl->f, 0, SEEK_END);
  const long end = std::ftell(impl->f);
  std::fseek(impl->f, cur, SEEK_SET);
  return end > 0 ? static_cast<size_t>(end) : 0;
}
uint64_t HalFile::fileSize64() { return fileSize(); }
uint32_t HalFile::modificationTime() {
  if (!impl) return 0;
  // Live mtime when the file is still open/written; cached value for dirs and
  // after close (callers query modificationTime() on open handles).
  if (impl->mtime != 0) return impl->mtime;
  return 0;
}
bool HalFile::seek(size_t pos) { return impl && impl->f && std::fseek(impl->f, static_cast<long>(pos), SEEK_SET) == 0; }
bool HalFile::seek64(uint64_t pos) { return seek(static_cast<size_t>(pos)); }
bool HalFile::seekCur(int64_t offset) { return impl && impl->f && std::fseek(impl->f, static_cast<long>(offset), SEEK_CUR) == 0; }
bool HalFile::seekSet(size_t offset) { return seek(offset); }
bool HalFile::truncate(uint64_t length) {
  if (!impl || !impl->f) return false;
  flush();
  return ::ftruncate(fileno(impl->f), static_cast<off_t>(length)) == 0;
}
int HalFile::available() const {
  if (!impl || !impl->f) return 0;
  const long cur = std::ftell(impl->f);
  std::fseek(impl->f, 0, SEEK_END);
  const long end = std::ftell(impl->f);
  std::fseek(impl->f, cur, SEEK_SET);
  return end > cur ? static_cast<int>(end - cur) : 0;
}
size_t HalFile::position() const { return impl && impl->f ? static_cast<size_t>(std::ftell(impl->f)) : 0; }
int HalFile::read(void* buf, size_t count) { return impl && impl->f ? static_cast<int>(std::fread(buf, 1, count, impl->f)) : -1; }
int HalFile::read() { return impl && impl->f ? std::fgetc(impl->f) : -1; }
size_t HalFile::write(const uint8_t* buf, size_t count) { return impl && impl->f ? std::fwrite(buf, 1, count, impl->f) : 0; }
size_t HalFile::write(const void* buf, size_t count) { return write(static_cast<const uint8_t*>(buf), count); }
size_t HalFile::write(uint8_t b) { return write(&b, 1); }
bool HalFile::isDirectory() const { return impl && impl->isDir; }
void HalFile::rewindDirectory() {
  if (impl) impl->dirIndex = 0;
}
bool HalFile::close() {
  if (!impl) return false;
  bool ok = true;
  if (impl->f) ok = std::fclose(impl->f) == 0;
  impl->f = nullptr;
  impl.reset();
  return ok;
}
bool HalFile::isOpen() const { return impl && (impl->f != nullptr || impl->isDir); }
HalFile::operator bool() const { return isOpen(); }

HalFile HalFile::openNextFile() {
  if (!impl || !impl->isDir) return HalFile();
  // Each call opens the directory fresh and picks the entry at dirIndex: the
  // firmware iterates small directories, so this stays cheap and keeps the
  // iteration stateless across HalFile copies.
  DIR* d = ::opendir(impl->dirPath.c_str());
  if (!d) return HalFile();
  struct dirent* ent;
  size_t idx = 0;
  std::string chosen;
  while ((ent = ::readdir(d)) != nullptr) {
    if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
    if (idx++ == impl->dirIndex) {
      chosen = ent->d_name;
      break;
    }
  }
  ::closedir(d);
  if (chosen.empty()) return HalFile();
  impl->dirIndex++;
  const std::string childPath = impl->dirPath + "/" + chosen;
  return Storage.open(childPath.c_str());
}
