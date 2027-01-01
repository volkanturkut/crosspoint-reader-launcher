// Android implementation of CrossPoint's storage HAL.
//
// The firmware addresses an SD card by absolute FAT paths ("/books/x.epub",
// "/.crosspoint/settings.json"). On Android the same tree lives inside the
// app's files directory, which this HAL maps onto POSIX file I/O so the reader
// firmware can be used unchanged.
#pragma once

#include <Print.h>
#include <WString.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

typedef int oflag_t;
// SdFat-style open flags used by upstream code (HalStorage::open(path, O_WRITE | O_CREAT)).
// Android's bionic already defines these as O_* macros, so map the names onto them.
#ifndef O_RDONLY
#define O_RDONLY 0
#endif
#ifndef O_WRONLY
#define O_WRONLY 1
#endif
#ifndef O_RDWR
#define O_RDWR 2
#endif
#ifndef O_CREAT
#define O_CREAT 0x40
#endif
#ifndef O_TRUNC
#define O_TRUNC 0x200
#endif
#ifndef O_APPEND
#define O_APPEND 0x400
#endif
#ifndef O_READ
#define O_READ O_RDONLY
#endif
#ifndef O_WRITE
#define O_WRITE O_WRONLY
#endif
#ifndef O_AT_END
#define O_AT_END O_APPEND
#endif

class HalFile;

enum class UsbDriveState : uint8_t {
  Unsupported,
  WaitingForHost,
  Connected,
  Ejected,
  Disconnected,
  IoError,
};

class HalStorage {
 public:
  HalStorage();
  void setRoot(const std::string& root);
  const std::string& root() const { return root_; }
  // Translate a firmware path ("/books/a.epub") to a host path.
  std::string hostPath(const std::string& path) const;

  bool begin();
  void prepareForDeepSleep() {}
  bool beginUsbDrive() { return false; }
  bool disconnectUsbDriveHost() { return false; }
  void endUsbDrive() {}
  UsbDriveState usbDriveState() const { return UsbDriveState::Unsupported; }
  bool usbDriveHostSuspended() const { return false; }
  uint64_t sdTotalBytes();
  bool sdUsedBytes(uint64_t& usedBytes);

  String readFile(const char* path);
  bool readFileToStream(const char* path, Print& out, size_t chunkSize = 256);
  bool readFileToString(const char* moduleName, const std::string& path, size_t cap, std::string& out);
  bool writeFile(const char* path, const String& content);
  bool ensureDirectoryExists(const char* path);

  HalFile open(const char* path, const oflag_t oflag = O_RDONLY);
  bool mkdir(const char* path, const bool pFlag = true);
  bool exists(const char* path);
  bool remove(const char* path);
  bool rename(const char* oldPath, const char* newPath);
  bool replaceFile(const char* tmpPath, const char* path);
  bool rmdir(const char* path);
  // Recursive: removes the directory and everything below it (SDCardManager::removeDir).
  bool removeDir(const char* path);

  bool openFileForRead(const char* moduleName, const char* path, HalFile& file);
  bool openFileForRead(const char* moduleName, const std::string& path, HalFile& file);
  bool openFileForWrite(const char* moduleName, const char* path, HalFile& file);
  bool openFileForWrite(const char* moduleName, const std::string& path, HalFile& file);
  bool openFileForWrite(const char* moduleName, const String& path, HalFile& file);
  bool openFileForWrite(const char* moduleName, const char* path, bool truncate, HalFile& file);

  static HalStorage& getInstance() { return instance; }

 private:
  static HalStorage instance;
  std::string root_;
};

#define Storage HalStorage::getInstance()

class HalFile : public Print {
  friend class HalStorage;
  class Impl;
  std::unique_ptr<Impl> impl;
  explicit HalFile(std::unique_ptr<Impl> impl);

 public:
  HalFile();
  ~HalFile();
  HalFile(HalFile&&) noexcept;
  HalFile& operator=(HalFile&&) noexcept;
  HalFile(const HalFile&) = delete;
  HalFile& operator=(const HalFile&) = delete;

  void flush();
  size_t getName(char* name, size_t len);
  String name() const;
  size_t size();
  size_t fileSize();
  uint64_t fileSize64();
  uint32_t modificationTime();
  bool seek(size_t pos);
  bool seek64(uint64_t pos);
  bool seekCur(int64_t offset);
  bool seekSet(size_t offset);
  bool truncate(uint64_t length);
  int available() const;
  size_t position() const;
  int read(void* buf, size_t count);
  int read();  // read a single byte
  size_t write(const uint8_t* buf, size_t count) override;
  size_t write(const void* buf, size_t count);
  size_t write(uint8_t b) override;
  bool isDirectory() const;
  void rewindDirectory();
  bool close();
  HalFile openNextFile();
  bool isOpen() const;
  operator bool() const;
  // Path this file was opened with (used by firmware streaming helpers).
  const std::string& path() const;
};
