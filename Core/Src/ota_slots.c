/**
  ******************************************************************************
  * @file    ota_slots.c
  * @brief   A/B slot handling: descriptor, guards, CRC32/SHA-256, commit.
  ******************************************************************************
  */
#include "ota_slots.h"
#include "main.h"
#include <string.h>

extern HASH_HandleTypeDef hhash;      /* defined in main.c, SHA-256 + HASH_BYTE_SWAP */

/* Flash is memory mapped. Redefined by the PC unit test. */
#ifndef OTA_PTR
#define OTA_PTR(a)  ((const uint8_t *)(uintptr_t)(a))
#endif

/* Name of the HAL one-shot SHA-256 call. Check it against
   stm32h5xx_hal_hash.h in your Cube package and adjust if it differs. */
#ifndef OTA_HAL_SHA256
#define OTA_HAL_SHA256(in, len, out) \
  HAL_HASH_Start(&hhash, (uint8_t *)(in), (len), (out), 5000U)
#endif

/* ------------------------------------------------------------------------- */
uint32_t OTA_Crc32(const void *data, uint32_t len)
{
  static const uint32_t table[16] =
  {
    0x00000000U, 0x1DB71064U, 0x3B6E20C8U, 0x26D930ACU,
    0x76DC4190U, 0x6B6B51F4U, 0x4DB26158U, 0x5005713CU,
    0xEDB88320U, 0xF00F9344U, 0xD6D6A3E8U, 0xCB61B38CU,
    0x9B64C2B0U, 0x86D3D2D4U, 0xA00AE278U, 0xBDBDF21CU
  };
  const uint8_t *p = (const uint8_t *)data;
  uint32_t crc = 0xFFFFFFFFU;

  while (len-- != 0U)
  {
    crc ^= *p++;
    crc = (crc >> 4) ^ table[crc & 0xFU];
    crc = (crc >> 4) ^ table[crc & 0xFU];
  }
  return ~crc;
}

int OTA_Sha256(uint32_t addr, uint32_t len, uint8_t out[32])
{
  return (OTA_HAL_SHA256(addr, len, out) == HAL_OK) ? 0 : -1;
}

/* ------------------------------------------------------------------------- */
uint32_t OTA_SlotAddr(uint32_t slot)
{
  return (slot == 0U) ? OTA_SLOT_A_ADDR : OTA_SLOT_B_ADDR;
}

static uint8_t Desc_Read(uint32_t addr, OTA_Descriptor_t *d)
{
  memcpy(d, OTA_PTR(addr), sizeof(*d));

  if ((d->magic != OTA_DESC_MAGIC) || (d->version != OTA_DESC_VERSION) ||
      (d->active_slot > 1U))
  {
    return 0U;
  }
  return (d->desc_crc == OTA_Crc32(d, sizeof(*d) - 4U)) ? 1U : 0U;
}

/**
  * @brief  Find the newest valid descriptor.
  * @param  newest_addr  (optional) flash address of the copy that was used
  * @param  older_addr   (optional) address of the other copy = where the next
  *                      descriptor must be written
  * @retval 1 if a valid descriptor exists
  */
uint8_t OTA_ReadDescriptor(OTA_Descriptor_t *out, uint32_t *newest_addr, uint32_t *older_addr)
{
  OTA_Descriptor_t a, b;
  uint8_t va = Desc_Read(OTA_DESC0_ADDR, &a);
  uint8_t vb = Desc_Read(OTA_DESC1_ADDR, &b);

  if ((va == 0U) && (vb == 0U))
  {
    if (older_addr  != NULL) { *older_addr  = OTA_DESC0_ADDR; }
    if (newest_addr != NULL) { *newest_addr = 0U; }
    return 0U;
  }

  if ((va != 0U) && ((vb == 0U) || ((int32_t)(a.seq - b.seq) > 0)))
  {
    *out = a;
    if (newest_addr != NULL) { *newest_addr = OTA_DESC0_ADDR; }
    if (older_addr  != NULL) { *older_addr  = OTA_DESC1_ADDR; }
  }
  else
  {
    *out = b;
    if (newest_addr != NULL) { *newest_addr = OTA_DESC1_ADDR; }
    if (older_addr  != NULL) { *older_addr  = OTA_DESC0_ADDR; }
  }
  return 1U;
}

/** The slot an update may write to: the one that is NOT active. */
uint32_t OTA_TargetSlot(void)
{
  OTA_Descriptor_t d;

  if (OTA_ReadDescriptor(&d, NULL, NULL) != 0U)
  {
    return (d.active_slot & 1U) ^ 1U;
  }
  return 0U;                              /* nothing installed yet: use slot A */
}

/* ------------------------------------------------------------------------- */
uint8_t OTA_VectorOk(uint32_t slot_addr, uint32_t size)
{
  uint32_t sp, pc;

  memcpy(&sp, OTA_PTR(slot_addr),      4U);
  memcpy(&pc, OTA_PTR(slot_addr + 4U), 4U);

  if ((sp < OTA_RAM_START) || (sp > OTA_RAM_END))        { return 0U; }
  if ((pc & 1U) == 0U)                                   { return 0U; }   /* Thumb bit */
  if ((pc < slot_addr) || (pc >= (slot_addr + size)))    { return 0U; }
  return 1U;
}

uint8_t OTA_SlotImageOk(const OTA_Descriptor_t *d, uint32_t slot, uint32_t check_flags)
{
  const OTA_SlotInfo_t *s = &d->slot[slot & 1U];
  uint32_t addr = OTA_SlotAddr(slot);
  uint8_t  sha[32];

  if ((s->size == 0U) || (s->size > OTA_SLOT_SIZE) || ((s->size & 15U) != 0U)) { return 0U; }
  if (OTA_VectorOk(addr, s->size) == 0U)                                       { return 0U; }

  if (((check_flags & OTA_FLAG_CRC_AT_BOOT) != 0U) &&
      (OTA_Crc32(OTA_PTR(addr), s->size) != s->crc))
  {
    return 0U;
  }
  if ((check_flags & OTA_FLAG_SHA_AT_BOOT) != 0U)
  {
    if ((OTA_Sha256(addr, s->size, sha) != 0) || (memcmp(sha, s->sha256, 32U) != 0))
    {
      return 0U;
    }
  }
  return 1U;
}

/* ---- Guards for the FDCAN handlers -------------------------------------- */

/** Every sector in the erase list must lie inside the inactive slot.
  * list_be: sector numbers, 2 bytes each, MSB first, counted from 0x08000000. */
uint8_t OTA_EraseListAllowed(const uint8_t *list_be, uint16_t count)
{
  uint32_t base = OTA_SlotAddr(OTA_TargetSlot());
  uint32_t k, idx, addr;

  if ((count == 0U) || (count > 32U))
  {
    return 0U;
  }
  for (k = 0U; k < count; k++)
  {
    idx  = ((uint32_t)list_be[2U * k] << 8) | list_be[(2U * k) + 1U];
    addr = OTA_FLASH_BASE + (idx * OTA_SECTOR_SIZE);
    if ((addr < base) || (addr >= (base + OTA_SLOT_SIZE)))
    {
      return 0U;
    }
  }
  return 1U;
}

uint8_t OTA_WriteAllowed(uint32_t addr, uint32_t len)
{
  uint32_t base = OTA_SlotAddr(OTA_TargetSlot());

  if ((len == 0U) || (len > 256U))                    { return 0U; }
  if ((addr < base) || ((addr + len) > (base + OTA_SLOT_SIZE))) { return 0U; }
  return 1U;
}

/** "Go" is only accepted for the slot the descriptor marks as active. */
uint8_t OTA_GoAllowed(uint32_t addr)
{
  OTA_Descriptor_t d;

  if (OTA_ReadDescriptor(&d, NULL, NULL) == 0U)
  {
    return 0U;
  }
  return (addr == OTA_SlotAddr(d.active_slot)) ? 1U : 0U;
}

/* ---- Descriptor programming --------------------------------------------- */
static int Flash_WriteDescriptor(uint32_t addr, const OTA_Descriptor_t *d)
{
  FLASH_EraseInitTypeDef e;
  uint32_t err = 0U;
  uint32_t i;
  int rc = 0;

  memset(&e, 0, sizeof(e));
  e.TypeErase = FLASH_TYPEERASE_SECTORS;
  e.Banks     = (addr >= OTA_BANK2_BASE) ? FLASH_BANK_2 : FLASH_BANK_1;
  e.Sector    = (addr - ((addr >= OTA_BANK2_BASE) ? OTA_BANK2_BASE : OTA_FLASH_BASE))
                / OTA_SECTOR_SIZE;
  e.NbSectors = 1U;

  HAL_FLASH_Unlock();
  if (HAL_FLASHEx_Erase(&e, &err) != HAL_OK)
  {
    rc = -1;
  }
  for (i = 0U; (rc == 0) && (i < (sizeof(*d) / 16U)); i++)
  {
    if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_QUADWORD, addr + (16U * i),
                          (uint32_t)((const uint8_t *)d + (16U * i))) != HAL_OK)
    {
      rc = -1;
    }
  }
  HAL_FLASH_Lock();

#if defined(HAL_ICACHE_MODULE_ENABLED)
  (void)HAL_ICACHE_Invalidate();          /* do not read a stale descriptor */
#endif
  return rc;
}

/**
  * @brief  Verify the freshly written inactive slot and make it the active one.
  *         Nothing is changed unless both CRC32 and SHA-256 match the values
  *         sent by the host. The old slot stays untouched either way.
  */
uint8_t OTA_Commit(uint32_t slot_addr, uint32_t size, uint32_t crc, const uint8_t sha256[32])
{
  static OTA_Descriptor_t nd __attribute__((aligned(16)));
  OTA_Descriptor_t cur, chk;
  uint32_t newest = 0U, older = OTA_DESC0_ADDR, chk_addr = 0U;
  uint32_t target;
  uint8_t  have, calc[32];

  have   = OTA_ReadDescriptor(&cur, &newest, &older);
  target = OTA_TargetSlot();

  if (slot_addr != OTA_SlotAddr(target))                               { return OTA_ERR_STATE; }
  if ((size == 0U) || (size > OTA_SLOT_SIZE) || ((size & 15U) != 0U))  { return OTA_ERR_LEN; }
  if (OTA_VectorOk(slot_addr, size) == 0U)                             { return OTA_ERR_VECTOR; }
  if (OTA_Crc32(OTA_PTR(slot_addr), size) != crc)                      { return OTA_ERR_CRC; }
  if ((OTA_Sha256(slot_addr, size, calc) != 0) || (memcmp(calc, sha256, 32U) != 0))
  {
    return OTA_ERR_SHA;
  }

  /* Build the new descriptor: keep the old slot's info, replace the new one */
  memset(&nd, 0, sizeof(nd));
  if (have != 0U)
  {
    nd = cur;
  }
  nd.magic       = OTA_DESC_MAGIC;
  nd.version     = OTA_DESC_VERSION;
  nd.seq         = (have != 0U) ? (cur.seq + 1U) : 1U;
  nd.active_slot = target;
  nd.flags       = (have != 0U) ? cur.flags : OTA_FLAG_CRC_AT_BOOT;
  nd.slot[target].size = size;
  nd.slot[target].crc  = crc;
  memcpy(nd.slot[target].sha256, sha256, 32U);
  nd.desc_crc    = OTA_Crc32(&nd, sizeof(nd) - 4U);

  /* Write into the OLDER copy: the current valid one is never touched */
  if (Flash_WriteDescriptor(older, &nd) != 0)
  {
    return OTA_ERR_FLASH;
  }

  if ((OTA_ReadDescriptor(&chk, &chk_addr, NULL) == 0U) ||
      (chk_addr != older) || (chk.seq != nd.seq) || (chk.active_slot != target))
  {
    return OTA_ERR_VERIFY;
  }
  return OTA_OK;
}
