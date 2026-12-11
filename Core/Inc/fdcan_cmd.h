/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef FDCAN_CMD_H
#define FDCAN_CMD_H

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/* Includes ------------------------------------------------------------------*/
/* Exported types ------------------------------------------------------------*/
/* Exported constants --------------------------------------------------------*/
#define OPENBL_FDCAN_VERSION             0x10U      /* Open Bootloader FDCAN protocol V1.0 */
#define FDCAN_RAM_BUFFER_SIZE            1164U      /* Size of FDCAN buffer used to store received data from the host */

/* Exported macro ------------------------------------------------------------*/
/* Exported variables --------------------------------------------------------*/
extern uint8_t TxData[FDCAN_RAM_BUFFER_SIZE];
extern uint8_t RxData[FDCAN_RAM_BUFFER_SIZE];

/* Exported functions ------------------------------------------------------- */
CommandsTypeDef *OPENBL_FDCAN_GetCommandsList(void);
void OPENBL_FDCAN_SetCommandsList(CommandsTypeDef *pFdcanCmd);
void OPENBL_FDCAN_GetCommand(void);
void OPENBL_FDCAN_GetVersion(void);
void OPENBL_FDCAN_GetID(void);
void OPENBL_FDCAN_ReadMemory(void);
void OPENBL_FDCAN_WriteMemory(void);
void OPENBL_FDCAN_Go(void);
void OPENBL_FDCAN_ReadoutProtect(void);
void OPENBL_FDCAN_ReadoutUnprotect(void);
void OPENBL_FDCAN_EraseMemory(void);
void OPENBL_FDCAN_WriteProtect(void);
void OPENBL_FDCAN_WriteUnprotect(void);
void OPENBL_FDCAN_SpecialCommand(void);
void OPENBL_FDCAN_ExtendedSpecialCommand(void);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* OPENBL_FDCAN_CMD_H */
