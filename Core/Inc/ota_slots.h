/**
  ******************************************************************************
  * @file    ota_slots.h
  * @brief   A/B slot layout, boot descriptor v2 and update-safety helpers
  *          for the FDCAN OpenBootloader (STM32H563).
  *
  * Flash map (2 MB, 8 KB sectors, two 1 MB banks):
  *
  *   0x08000000  Bootloader                128 KB   (sectors   0..15)
  *   0x08020000  Slot A                    896 KB   (sectors  16..127)  bank 1
  *   0x08100000  Slot B                    896 KB   (sectors 128..239)  bank 2
  *   0x081E0000  (unused)                  112 KB
  *   0x081FC000  Descriptor copy 0           8 KB   (sector 254)
  *   0x081FE000  Descriptor copy 1           8 KB   (sector 255)
  *
  * The two descriptor copies are written alternately with an increasing
  * sequence number. The newest copy with a valid CRC wins, so there is always
  * one valid descriptor, even if power fails in the middle of an update.
  ******************************************************************************
  */
#ifndef OTA_SLOTS_H
#define OTA_SLOTS_H

#include <stdint.h>

/* ---- Layout (must match ota_flasher.py) ---------------------------------- */
#define OTA_FLASH_BASE       0x08000000U
#define OTA_BANK2_BASE       0x08100000U
#define OTA_SECTOR_SIZE      0x00002000U

#define OTA_SLOT_A_ADDR      0x08040000U     /* CHECK: must be above the end of your bootloader */
#define OTA_SLOT_B_ADDR      0x08100000U
#define OTA_SLOT_SIZE        0x000E0000U

#define OTA_DESC0_ADDR       0x081FC000U
#define OTA_DESC1_ADDR       0x081FE000U

#define OTA_RAM_START        0x20000000U
#define OTA_RAM_END          0x200A0000U

/* Mass erase would wipe the bootloader and the active slot: keep it off */
#define OTA_ALLOW_MASS_ERASE 0U

/* After a rejected update the bootloader itself starts the old (active) application */
#define OTA_JUMP_ON_FAIL     1U

/* Busy-wait before NVIC_SystemReset() so the last ACK/NACK frame can leave the CAN
   transceiver (~100000 = a few ms at 80 MHz). Set 0 for an immediate reset. */
#define OTA_RESET_DELAY_LOOPS 100000U

/* Update watchdog (IWDG). Armed by the first erase/write/commit command of an update
   session and refreshed by every further one. If the bootloader hangs anywhere
   (blocking CAN read, HAL call, fault), the board resets itself after about
   OTA_WDG_RELOAD / 125 s and starts the old application (fast boot).
   An IWDG cannot be stopped, so once armed the bootloader never jumps: Go becomes a
   software reset. Set OTA_WATCHDOG to 0 while debugging with breakpoints. */
#define OTA_WATCHDOG         1U
#define OTA_WDG_RELOAD       1000U           /* LSI 32 kHz / 256 = 125 Hz -> 1000 = 8 s */

/* Progress markers: during OTA_Commit the bootloader sends one byte (0xA0 | stage) per
   stage, so ota_flasher.py can tell where it stopped if the board goes silent. */
#define OTA_TRACE            1U

/* Extended Special Command opcode used for "verify + commit" */
#define OTA_OP_COMMIT        0xB001U
/* Extended Special Command opcode: software reset, boots the active slot at once */
#define OTA_OP_RESET         0xB002U
/* Written to TAMP->BKP1R before our own reset: skip the 5 s host window once */
#define OTA_FASTBOOT_MAGIC   0xFA57B007U

/* ---- Descriptor ---------------------------------------------------------- */
#define OTA_DESC_MAGIC       0x42434647U     /* 'BCFG' */
#define OTA_DESC_VERSION     2U
#define OTA_FLAG_CRC_AT_BOOT 0x00000001U     /* verify CRC32 of the slot at every boot */
#define OTA_FLAG_SHA_AT_BOOT 0x00000002U     /* verify SHA-256 as well (slower)        */

typedef struct
{
  uint32_t size;          /* image length in bytes (multiple of 16)  */
  uint32_t crc;           /* CRC32 (zlib) over `size` bytes          */
  uint8_t  sha256[32];    /* SHA-256 over `size` bytes               */
} OTA_SlotInfo_t;

typedef struct
{
  uint32_t       magic;
  uint32_t       version;
  uint32_t       seq;            /* newest descriptor has the highest seq */
  uint32_t       active_slot;    /* 0 = A, 1 = B                          */
  uint32_t       flags;
  OTA_SlotInfo_t slot[2];
  uint32_t       reserved[2];
  uint32_t       desc_crc;       /* CRC32 over all previous bytes         */
} OTA_Descriptor_t;              /* 112 bytes = 7 flash quad-words        */

typedef char ota_descriptor_size_check[(sizeof(OTA_Descriptor_t) == 112U) ? 1 : -1];

/* ---- Result codes of OTA_Commit (also sent to the host after a NACK) ----- */
typedef enum
{
  OTA_OK         = 0,
  OTA_ERR_STATE  = 1,   /* address is not the inactive slot             */
  OTA_ERR_LEN    = 2,   /* bad image length                             */
  OTA_ERR_VECTOR = 3,   /* initial SP / reset vector not plausible      */
  OTA_ERR_CRC    = 4,   /* CRC32 of flash != value from host            */
  OTA_ERR_SHA    = 5,   /* SHA-256 of flash != value from host          */
  OTA_ERR_FLASH  = 6,   /* descriptor erase/program failed              */
  OTA_ERR_VERIFY = 7    /* descriptor read-back did not match           */
} OTA_Result_t;

/* ---- API ----------------------------------------------------------------- */
uint32_t OTA_Crc32(const void *data, uint32_t len);          /* == Python zlib.crc32 */
int      OTA_Sha256(uint32_t addr, uint32_t len, uint8_t out[32]);   /* 0 = OK */

uint32_t OTA_SlotAddr(uint32_t slot);
uint8_t  OTA_ReadDescriptor(OTA_Descriptor_t *out, uint32_t *newest_addr, uint32_t *older_addr);
uint32_t OTA_TargetSlot(void);                               /* inactive slot (A if no descriptor) */
uint8_t  OTA_VectorOk(uint32_t slot_addr, uint32_t size);
uint8_t  OTA_SlotImageOk(const OTA_Descriptor_t *d, uint32_t slot, uint32_t check_flags);

/* Guards used by the FDCAN command handlers */
uint8_t  OTA_EraseListAllowed(const uint8_t *list_be, uint16_t count);
uint8_t  OTA_WriteAllowed(uint32_t addr, uint32_t len);
uint8_t  OTA_GoAllowed(uint32_t addr);

void     OTA_Progress(uint8_t stage);        /* implemented in fdcan_cmd.c */

/* Verify CRC32 + SHA-256 of the inactive slot, then switch the active slot */
uint8_t  OTA_Commit(uint32_t slot_addr, uint32_t size, uint32_t crc, const uint8_t sha256[32]);

#endif /* OTA_SLOTS_H */
