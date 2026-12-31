#pragma once

#include "nest_types.h"

// Sends /worker.bin from the SD card to the scanners, one after the other.
// Protocol and keys: common/wasp_update.h.

enum UpdateStage : uint8_t {
  UPD_CLOSED,
  UPD_CHECKING,     // reading the file
  UPD_NO_FILE,
  UPD_BAD_FILE,     // not a scanner build
  UPD_READY,        // file is fine, nothing running
  UPD_RUNNING,
};

enum UpdateScanner : uint8_t {
  UPS_UNKNOWN,      // has not reported, or its firmware is too old for this
  UPS_NO_ROOM,      // needs flashing by USB once
  UPS_FOREIGN,      // paired with another Nest
  UPS_CURRENT,      // runs the build on the card
  UPS_OLD,
  UPS_WAITING,      // its turn comes
  UPS_LOADING,
  UPS_RESTARTING,
  UPS_FAILED,
};

// Loop task:
void          updateOpen();          // looks at the file on the card
void          updateStart();         // all scanners that run another build
void          updateClose();
void          updateTick();
UpdateStage   updateStage();
UpdateScanner updateScanner(const uint8_t mac[6]);
int           updatePercent();       // of the file being checked or loaded
bool          updateRunning();

void updateBegin();                  // at the start
void updateRoutes();                 // before server.begin()
// Log task: answers a scanner's INFO packet. The caller has checked the crc.
void updateOnInfo(const uint8_t* data, size_t len);
