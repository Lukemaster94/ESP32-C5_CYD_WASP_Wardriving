#pragma once

#include <stddef.h>
#include <stdint.h>

// Snapshot of the log files on the SD card for the file screens. Loop task only.

enum FilesState : uint8_t { FILES_READY, FILES_BUSY };   // busy = SD held by another task

struct FolderEntry {
  char     mac12[13];
  bool     isNest;
  int      files;
  uint32_t bytes;
};

enum FileState : uint8_t { FILE_NEW, FILE_WIGLE_ONLY, FILE_WDG_ONLY, FILE_UPLOADED, FILE_OPEN, FILE_OTHER,
                           FILE_UNSURE };   // sent, but no answer: at least one service may have it

struct FileEntry {
  char      name[56];
  uint32_t  bytes;
  FileState state;
  uint8_t   sent;      // bits of nest_upload_state.h
};

FilesState         filesState();
void               loadFolders();
int                folderCount();
const FolderEntry& folderAt(int i);

void             loadFiles(const char* mac12);   // newest first
void             freeFiles();                    // when no file screen is open
int              fileCount();
const FileEntry& fileAt(int i);
// Local date and time from the file name, else the name itself.
void             fileTitle(const FileEntry& f, char* out, size_t len);
// UTC to German local time, summer time included.
uint32_t         localTime(uint32_t utc);
bool             deleteFile(int i);
// The user wants a FILE_UNSURE file sent again to the services that did not answer.
bool             releaseFile(int i);
