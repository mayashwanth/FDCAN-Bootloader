
/* Includes ------------------------------------------------------------------*/
#include <bootloader.h>
#include "main.h"

#include "core.h"
#include "mem.h"
#include "fdcan_cmd.h"
#include "fdcan_interface.h"
#include "iwdg_interface.h"

/* Private typedef -----------------------------------------------------------*/
/* Private define ------------------------------------------------------------*/
/* Private macro -------------------------------------------------------------*/
/* Private variables ---------------------------------------------------------*/
static HandleTypeDef IWDG_Handle;
static HandleTypeDef FDCAN_Handle;


static OpsTypeDef FDCAN_Ops =
{
  OPENBL_FDCAN_Configuration,
  OPENBL_FDCAN_DeInit,
  OPENBL_FDCAN_ProtocolDetection,
  OPENBL_FDCAN_GetCommandOpcode,
  OPENBL_FDCAN_SendByte
};


static OpsTypeDef IWDG_Ops =
{
  OPENBL_IWDG_Configuration,
  NULL,
  NULL,
  NULL,
  NULL
};

/* Exported variables --------------------------------------------------------*/
uint16_t SpecialCmdList[SPECIAL_CMD_MAX_NUMBER] =
{
  SPECIAL_CMD_DEFAULT
};

uint16_t ExtendedSpecialCmdList[EXTENDED_SPECIAL_CMD_MAX_NUMBER] =
{
  SPECIAL_CMD_DEFAULT
};

/* Private function prototypes -----------------------------------------------*/
/* Private functions ---------------------------------------------------------*/

/**
  * @brief  Initialize open Bootloader.
  * @retval None.
  */
void Bootloader_Init(void)
{
  /* Register FDCAN interfaces */
  FDCAN_Handle.p_Ops = &FDCAN_Ops;
  FDCAN_Handle.p_Cmd = OPENBL_FDCAN_GetCommandsList();

  if (OPENBL_RegisterInterface(&FDCAN_Handle) != SUCCESS)
  {
    Error_Handler();
  }

  /* Register IWDG interfaces */
  IWDG_Handle.p_Ops = &IWDG_Ops;
  IWDG_Handle.p_Cmd = NULL;

  if (OPENBL_RegisterInterface(&IWDG_Handle) != SUCCESS)
  {
    Error_Handler();
  }

  /* Initialize interfaces */
  OPENBL_Init();

  /* Register Flash memory interface */
  if (OPENBL_MEM_RegisterMemory(&FLASH_Descriptor) != SUCCESS)
  {
    Error_Handler();
  }

}

/**
  * @brief  DeInitialize Open Bootloader.
  * @retval None.
  */
void Bootloader_DeInit(void)
{
  System_DeInit();
}

/**
  * @brief  This function is used to select which protocol will be used when communicating with the host.
  * @retval None.
  */
void ProtocolDetection(void)
{
  static uint32_t interface_detected = 0U;

  if (interface_detected == 0U)
  {
    interface_detected = OPENBL_InterfaceDetection();

    /* De-initialize the interfaces that are not detected */
    if (interface_detected == 1U)
    {
      OPENBL_InterfacesDeInit();
    }
  }

  if (interface_detected == 1U)
  {
    OPENBL_CommandProcess();
  }
}
