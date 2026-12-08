#include "sdcard.h"

static void sdcard_warnDebugRisk(void) {
  size_t sdCount = sd_get_num();
  for (size_t i = 0; i < sdCount; i++) {
    sd_card_t *sdCard = sd_get_by_num(i);
    if ((sdCard != NULL) && !sdCard->use_card_detect) {
      DPRINTF(
          "WARNING: SD card-detect disabled on slot %u. "
          "When debugging, starting without an SD card can trigger assertions "
          "during init.\n",
          (unsigned)i);
    }
  }
}

static sdcard_status_t sdcardInit() {
  DPRINTF("Initializing SD card...\n");
  sdcard_warnDebugRisk();
  // Initialize the SD card
  bool success = sd_init_driver();
  if (!success) {
    DPRINTF("ERROR: Could not initialize SD card\r\n");
    return SDCARD_INIT_ERROR;
  }
  DPRINTF("SD card initialized.\n");

  sdcard_setSpiSpeedSettings();
  return SDCARD_INIT_OK;
}

FRESULT sdcard_mountFilesystem(FATFS *fsys, const char *drive) {
  // Mount the drive
  FRESULT fres = f_mount(fsys, drive, 1);
  if (fres != FR_OK) {
    DPRINTF("ERROR: Could not mount the filesystem. Error code: %d\n", fres);
  } else {
    DPRINTF("Filesystem mounted.\n");
  }
  return fres;
}

bool sdcard_dirExist(const char *dir) {
  FILINFO fno;
  FRESULT res = f_stat(dir, &fno);

  // Check if the result is OK and if the attribute indicates it's a directory
  bool dirExist = (res == FR_OK && (fno.fattrib & AM_DIR));
  DPRINTF("Directory %s exists: %s\n", dir, dirExist ? "true" : "false");
  return dirExist;
}

sdcard_status_t sdcard_ensureFolder(const char *folderName) {
  if ((folderName == NULL) || (folderName[0] == '\0') ||
      (strcmp(folderName, "/") == 0)) {
    DPRINTF("Empty or root folder name. Ignoring.\n");
    return SDCARD_INIT_OK;
  }

  bool folderExists = sdcard_dirExist(folderName);
  DPRINTF("Folder exists: %s\n", folderExists ? "true" : "false");
  if (folderExists) {
    return SDCARD_INIT_OK;
  }

  FRESULT fres = f_mkdir(folderName);
  if (fres != FR_OK) {
    DPRINTF("Error creating the folder.\n");
    return SDCARD_CREATE_FOLDER_ERROR;
  }
  DPRINTF("Folder created.\n");
  return SDCARD_INIT_OK;
}

sdcard_status_t sdcard_initFilesystem(FATFS *fsPtr, const char *folderName) {
  if ((fsPtr == NULL) || (folderName == NULL) || (folderName[0] == '\0')) {
    DPRINTF("Invalid SD filesystem initialization arguments.\n");
    return SDCARD_INIT_ERROR;
  }

  // Check the status of the sd card
  sdcard_status_t sdcardOk = sdcardInit();
  if (sdcardOk != SDCARD_INIT_OK) {
    DPRINTF("Error initializing the SD card.\n");
    return SDCARD_INIT_ERROR;
  }

  // Now try to mount the filesystem
  FRESULT fres;
  fres = sdcard_mountFilesystem(fsPtr, "0:");
  if (fres != FR_OK) {
    DPRINTF("Error mounting the filesystem.\n");
    return SDCARD_MOUNT_ERROR;
  }
  DPRINTF("Filesystem mounted.\n");

  return sdcard_ensureFolder(folderName);
}

void sdcard_changeSpiSpeed(int baudRateKbits) {
  size_t sdNum = sd_get_num();
  if (sdNum > 0) {
    int baudRate = baudRateKbits;
    if (baudRate > 0) {
      DPRINTF("Changing SD card baud rate to %i\n", baudRate);
      sd_card_t *sdCard = sd_get_by_num(sdNum - 1);
      if ((sdCard == NULL) || (sdCard->spi_if_p == NULL) ||
          (sdCard->spi_if_p->spi == NULL)) {
        DPRINTF("SD card SPI interface is not available\n");
        return;
      }
      sdCard->spi_if_p->spi->baud_rate = baudRate * SDCARD_KILOBAUD;
    } else {
      DPRINTF("Invalid baud rate. Using default value\n");
    }
  } else {
    DPRINTF("SD card not found\n");
  }
}

void sdcard_setSpiSpeedSettings() {
  // Get the SPI speed from the configuration
  SettingsConfigEntry *spiSpeed =
      settings_find_entry(gconfig_getContext(), PARAM_SD_BAUD_RATE_KB);
  int baudRate = 0;
  if (spiSpeed != NULL) {
    baudRate = atoi(spiSpeed->value);
  }

  // Clamp to a sane range; PARAM_SD_BAUD_RATE_KB is just a string in
  // shared config and a stale/typoed value (e.g. 999999) would otherwise
  // ask the SPI driver to clock past what the hardware sustains.
  if (baudRate > SDCARD_MAX_KHZ) {
    DPRINTF("Baud rate too high. Clamping to %d KHz\n", SDCARD_MAX_KHZ);
    baudRate = SDCARD_MAX_KHZ;
  }
  if (baudRate < SDCARD_MIN_KHZ) {
    DPRINTF("Baud rate too low. Clamping to %d KHz\n", SDCARD_MIN_KHZ);
    baudRate = SDCARD_MIN_KHZ;
  }

  sdcard_changeSpiSpeed(baudRate);
}
