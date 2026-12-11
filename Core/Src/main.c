/**
  ******************************************************************************
  * @file    main.c
  * @brief   FDCAN OpenBootloader - main program with dynamic application start
  ******************************************************************************
  * Boot flow after every reset:
  *   1. Initialise clocks and the FDCAN bootloader interface.
  *   2. Stay in the bootloader if the application asked for it (TAMP backup
  *      register magic) or if no valid boot descriptor / application exists.
  *   3. Otherwise wait BL_WAIT_MS for a CAN host. If any frame arrives, stay in
  *      the bootloader; if not, jump to the application.
  *
  * A/B update: the application lives in Slot A or Slot B (see ota_slots.h). The
  * active slot is stored in a power-fail-safe boot descriptor that the
  * bootloader itself writes, but only after CRC32 + SHA-256 of the new image
  * were verified (OTA_Commit). The old slot is never erased by an update.
  ******************************************************************************
  */

/* Includes ------------------------------------------------------------------*/
#include <bootloader.h>
#include "main.h"
#include "interfaces_conf.h"
#include "fdcan_interface.h"
#include "ota_slots.h"
#include <stdbool.h>

/* Private define ------------------------------------------------------------*/
/* Safety limits used by the final vector-table check before jumping */
#define FLASH_LIMIT         0x08200000U      /* end of 2 MB flash */
#define RAM_START           0x20000000U
#define RAM_END             0x200A0000U      /* 640 KB SRAM */

#define BL_WAIT_MS          15000U            /* time a host has to connect after reset */
#define BL_ENTRY_MAGIC      0xB00710ADU      /* written to TAMP->BKP0R by the application */

/* Optional: hold a button at reset to force the bootloader (set 1 and edit pin) */
#define BL_ENTRY_GPIO_ENABLE  0
#define BL_ENTRY_GPIO_PORT    GPIOC
#define BL_ENTRY_GPIO_PIN     GPIO_PIN_13
#define BL_ENTRY_GPIO_ACTIVE  GPIO_PIN_SET

/* Private typedef -----------------------------------------------------------*/

HASH_HandleTypeDef hhash;
PKA_HandleTypeDef hpka;
RNG_HandleTypeDef hrng;

/* Private function prototypes -----------------------------------------------*/
static void     SystemClock_Config(void);
static uint8_t  App_IsValid(uint32_t addr);
static uint8_t  Boot_SelectApp(uint32_t *addr);
static uint8_t  Bootloader_Requested(void);
static uint8_t  FastBoot_Requested(void);
static uint8_t  HostPresent(uint32_t window_ms);
void Bootloader_JumpToApplication(uint32_t address);

static void MX_HASH_Init(void);
static void MX_RNG_Init(void);
static void MX_PKA_Init(void);




/**
  * @brief  Main program.
  * @retval int.
  */
int main(void)
{
  uint32_t app_addr = 0U;

  HAL_Init();
  SystemClock_Config();
  Bootloader_Init();

  MX_HASH_Init();
  MX_RNG_Init();
  MX_PKA_Init();


//  HAL_PKA_ECDSAVerif();//verify and jump to Application if valid.

  uint8_t request = Bootloader_Requested();   /* also enables TAMP access */
  uint8_t fast    = FastBoot_Requested();     /* set by our own software reset (OTA_OP_RESET) */

  if ((request == 0U) && (Boot_SelectApp(&app_addr) != 0U))
  {
    if ((fast != 0U) || (HostPresent(BL_WAIT_MS) == 0U))
    {
      /* No host talked to us: start the application (returns only if invalid) */
      Bootloader_JumpToApplication(app_addr);
    }
  }

  /* Stay in the bootloader */
  while (1)
  {
    ProtocolDetection();
  }
}

/* Private functions ---------------------------------------------------------*/

/**
  * @brief  Basic sanity check of an application vector table.
  */
static uint8_t App_IsValid(uint32_t addr)
{
  uint32_t sp = *(volatile uint32_t *)addr;
  uint32_t pc = *(volatile uint32_t *)(addr + 4U);

  if ((sp < RAM_START) || (sp > RAM_END))             { return 0U; }
  if ((pc < addr) || (pc >= FLASH_LIMIT))             { return 0U; }
  if ((pc & 1U) == 0U)                                { return 0U; }   /* Thumb bit */

  return 1U;
}

/**
  * @brief  Pick the slot to boot from the newest valid descriptor.
  *         The active slot is tried first; if its image is damaged the other
  *         slot is used (if its stored CRC/SHA still matches). Otherwise the
  *         bootloader stays active.
  * @param  addr Receives the application start address.
  * @retval 1 if a valid application was found, else 0.
  */
static uint8_t Boot_SelectApp(uint32_t *addr)
{
  OTA_Descriptor_t d;
  uint32_t first;

  if (OTA_ReadDescriptor(&d, NULL, NULL) == 0U)
  {
    return 0U;
  }

  first = d.active_slot & 1U;

  if (OTA_SlotImageOk(&d, first, d.flags) != 0U)
  {
    *addr = OTA_SlotAddr(first);
    return 1U;
  }
  if (OTA_SlotImageOk(&d, first ^ 1U, d.flags) != 0U)
  {
    *addr = OTA_SlotAddr(first ^ 1U);
    return 1U;
  }
  return 0U;
}

/**
  * @brief  Did the application (or a button) request the bootloader?
  *         The application sets TAMP->BKP0R = BL_ENTRY_MAGIC and resets.
  */
static uint8_t Bootloader_Requested(void)
{
  uint8_t request = 0U;

  __HAL_RCC_RTC_CLK_ENABLE();
  HAL_PWR_EnableBkUpAccess();

  if (TAMP->BKP0R == BL_ENTRY_MAGIC)
  {
    TAMP->BKP0R = 0U;
    request = 1U;
  }

#if (BL_ENTRY_GPIO_ENABLE != 0)
  {
    GPIO_InitTypeDef gpio = {0U};
    __HAL_RCC_GPIOC_CLK_ENABLE();
    gpio.Pin  = BL_ENTRY_GPIO_PIN;
    gpio.Mode = GPIO_MODE_INPUT;
    gpio.Pull = (BL_ENTRY_GPIO_ACTIVE == GPIO_PIN_SET) ? GPIO_PULLDOWN : GPIO_PULLUP;
    HAL_GPIO_Init(BL_ENTRY_GPIO_PORT, &gpio);
    if (HAL_GPIO_ReadPin(BL_ENTRY_GPIO_PORT, BL_ENTRY_GPIO_PIN) == BL_ENTRY_GPIO_ACTIVE)
    {
      request = 1U;
    }
    HAL_GPIO_DeInit(BL_ENTRY_GPIO_PORT, BL_ENTRY_GPIO_PIN);
  }
#endif

  return request;
}

/**
  * @brief  Was this reset requested by the bootloader itself after an update?
  *         Then the 5 s host window is skipped once. Call after Bootloader_Requested().
  */
static uint8_t FastBoot_Requested(void)
{
  if (TAMP->BKP1R == OTA_FASTBOOT_MAGIC)
  {
    TAMP->BKP1R = 0U;
    return 1U;
  }
  return 0U;
}

/**
  * @brief  Wait up to window_ms for any frame from a CAN host.
  *         Uses the DWT cycle counter, so it does not depend on the HAL tick.
  * @retval 1 if a host sent something, 0 on timeout.
  */
static uint8_t HostPresent(uint32_t window_ms)
{
  uint32_t cycles = (SystemCoreClock / 1000U) * window_ms;

  DCB->DEMCR |= DCB_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0U;
  DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;

  while (DWT->CYCCNT < cycles)
  {
    if (OPENBL_FDCAN_ProtocolDetection() != 0U)
    {
      return 1U;                             /* frame stays in FIFO0 for the command loop */
    }
  }

  return 0U;
}

/**
  * @brief  Jump to an application. Also call this from OPENBL_FLASH_JumpToAddress()
  *         so the CAN "Go" command uses exactly the same clean hand-over.
  * @param  address Start of the application vector table.
  * @retval None (returns only if the image is invalid).
  */
void Bootloader_JumpToApplication(uint32_t address)
{
  uint32_t sp;
  uint32_t pc;
  uint32_t i;

  if (App_IsValid(address) == 0U)
  {
    return;
  }

  sp = *(volatile uint32_t *)address;
  pc = *(volatile uint32_t *)(address + 4U);

  System_DeInit();                           /* FDCAN, interfaces, clocks -> reset state */

  __disable_irq();

  SysTick->CTRL = 0U;                        /* stop SysTick */
  SysTick->LOAD = 0U;
  SysTick->VAL  = 0U;

  for (i = 0U; i < (sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0])); i++)
  {
    NVIC->ICER[i] = 0xFFFFFFFFU;             /* disable all interrupts */
    NVIC->ICPR[i] = 0xFFFFFFFFU;             /* clear pending ones */
  }

  SCB->VTOR = address;                       /* application vector table */
  __set_CONTROL(0U);                         /* thread mode on MSP */
  __ISB();
  __set_MSP(sp);
  __DSB();
  __ISB();

  __enable_irq();                            /* the app must not start with PRIMASK = 1 */

  ((void (*)(void))pc)();
}

/**
  * @brief  System Clock Configuration (verified against the STM32H5 HSI = 64 MHz)
  *            System Clock source            = PLL1 (HSI 64 MHz)
  *            PLL_M = 8  -> PLL input 8 MHz   (VCI range 8..16 MHz)
  *            PLL_N = 60 -> VCO 480 MHz       (wide VCO range)
  *            PLL_P = 6  -> SYSCLK = HCLK = 80 MHz
  *            PLL_Q = 6  -> 80 MHz  (FDCAN kernel clock: use FDCAN prescaler 4
  *                                   in fdcan_interface.c for 500 kbit/s / 2 Mbit/s)
  *            PLL_R = 2  -> 240 MHz (unused)
  *            AHB/APB prescalers             = 1
  *            Flash latency                  = 4 WS
  */
static void SystemClock_Config(void)
{
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0U};
  RCC_OscInitTypeDef RCC_OscInitStruct = {0U};
  RCC_CRSInitTypeDef RCC_CRSInitStruct = {0U};

  /* Voltage scaling 1 */
  if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK)
  {
    Error_Handler();
  }

  /* Activate PLL with HSI as source */
  RCC_OscInitStruct.OscillatorType      = RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_HSI48;
  RCC_OscInitStruct.HSIState            = RCC_HSI_ON;
  RCC_OscInitStruct.HSIDiv              = RCC_HSI_DIV1;             /* 64 MHz */
  RCC_OscInitStruct.HSI48State          = RCC_HSI48_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState        = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource       = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM            = 8U;
  RCC_OscInitStruct.PLL.PLLN            = 60U;
  RCC_OscInitStruct.PLL.PLLR            = 2U;
  RCC_OscInitStruct.PLL.PLLQ            = 6U;
  RCC_OscInitStruct.PLL.PLLP            = 6U;
  RCC_OscInitStruct.PLL.PLLRGE          = RCC_PLL1_VCIRANGE_3;      /* 8..16 MHz input */
  RCC_OscInitStruct.PLL.PLLVCOSEL       = RCC_PLL1_VCORANGE_WIDE;   /* 192..836 MHz VCO */
  RCC_OscInitStruct.PLL.PLLFRACN        = 0U;

  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    NVIC_SystemReset();
  }

  /* Select PLL as system clock source and configure bus clocks dividers */
  RCC_ClkInitStruct.ClockType      = (RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK2 | RCC_CLOCKTYPE_PCLK1
                                      | RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_PCLK3);
  RCC_ClkInitStruct.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider  = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB3CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
  {
    NVIC_SystemReset();
  }

  /* Configures CRS */
  RCC_CRSInitStruct.Prescaler             = RCC_CRS_SYNC_DIV1;
  RCC_CRSInitStruct.Source                = RCC_CRS_SYNC_SOURCE_USB;
  RCC_CRSInitStruct.Polarity              = RCC_CRS_SYNC_POLARITY_RISING;
  RCC_CRSInitStruct.ReloadValue           = __HAL_RCC_CRS_RELOADVALUE_CALCULATE(48000000U, 1000U);
  RCC_CRSInitStruct.ErrorLimitValue       = 34U;
  RCC_CRSInitStruct.HSI48CalibrationValue = 32U;

  HAL_RCCEx_CRSConfig(&RCC_CRSInitStruct);
}

/**
  * @brief  De-initialise the used protocols and their interrupts before the jump.
  * @retval None.
  */
void System_DeInit(void)
{
  HAL_SuspendTick();                         /* HAL time base off (SysTick or TIM6) */

  /* Interfaces de-initialization */
  (void)USARTx_DEINIT();
  (void)I2Cx_DEINIT();
  (void)SPIx_DEINIT();

  /* FDCAN: always reset it, even if it is the detected interface, so the
     application starts with a clean peripheral */
  FDCANx_FORCE_RESET();
  FDCANx_RELEASE_RESET();
  HAL_GPIO_DeInit(FDCANx_TX_GPIO_PORT, FDCANx_TX_PIN);
  HAL_GPIO_DeInit(FDCANx_RX_GPIO_PORT, FDCANx_RX_PIN);
  FDCANx_CLK_DISABLE();

  (void)HAL_HASH_DeInit(&hhash);
  (void)HAL_PKA_DeInit(&hpka);
  (void)HAL_RNG_DeInit(&hrng);

  (void)HAL_RCC_DeInit();

  /* Disable SPI interrupt */
  HAL_NVIC_DisableIRQ(SPIx_IRQ);
}
static void MX_HASH_Init(void)
{

  /* USER CODE BEGIN HASH_Init 0 */

  /* USER CODE END HASH_Init 0 */

  /* USER CODE BEGIN HASH_Init 1 */

  /* USER CODE END HASH_Init 1 */
  hhash.Instance = HASH;
  hhash.Init.DataType = HASH_BYTE_SWAP;               /* flash is a byte stream: matches hashlib */
  hhash.Init.Algorithm = HASH_ALGOSELECTION_SHA256;
  if (HAL_HASH_Init(&hhash) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN HASH_Init 2 */

  /* USER CODE END HASH_Init 2 */

}
static void MX_RNG_Init(void)
{

  /* USER CODE BEGIN RNG_Init 0 */

  /* USER CODE END RNG_Init 0 */

  /* USER CODE BEGIN RNG_Init 1 */

  /* USER CODE END RNG_Init 1 */
  hrng.Instance = RNG;
  hrng.Init.ClockErrorDetection = RNG_CED_ENABLE;
  if (HAL_RNG_Init(&hrng) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN RNG_Init 2 */

  /* USER CODE END RNG_Init 2 */

}
static void MX_PKA_Init(void)
{

  /* USER CODE BEGIN PKA_Init 0 */

  /* USER CODE END PKA_Init 0 */

  /* USER CODE BEGIN PKA_Init 1 */

  /* USER CODE END PKA_Init 1 */
  hpka.Instance = PKA;
  if (HAL_PKA_Init(&hpka) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN PKA_Init 2 */

  /* USER CODE END PKA_Init 2 */

}
/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None.
  */
void Error_Handler(void)
{
  while (true)
  {
  }
}

#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name.
  * @param  line: assert_param error line source number.
  * @retval None.
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* Infinite loop */
  while (true)
  {
  }
}
#endif /* USE_FULL_ASSERT */
