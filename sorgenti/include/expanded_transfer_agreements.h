#ifndef EXPANDED_TRANSFER_AGREEMENTS_H
#define EXPANDED_TRANSFER_AGREEMENTS_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t player;
    uint16_t seller, buyer;
    uint32_t fee;
    int32_t signed_day, arrival_day;
    int32_t completed_day; /* -1 until the roster change succeeds */
} ExpandedTransferAgreement;

size_t ExpTransfer_Count(void);
int ExpTransfer_HasSaveData(void);
int ExpTransfer_GetClubBalance(uint16_t club, int32_t *balance);
void ExpTransfer_SetClubBalance(uint16_t club, int32_t balance);
const ExpandedTransferAgreement *ExpTransfer_At(size_t index);
int ExpTransfer_Add(ExpandedTransferAgreement agreement);
uint32_t ExpTransfer_ListedPlayer(uint16_t club);
void ExpTransfer_SetListedPlayer(uint16_t club, uint32_t player);
void ExpTransfer_Reset(void);
void ExpTransfer_PruneHistory(int32_t first_day);

/* The optional CAR tail is appended to the existing atomic save. */
int ExpTransfer_AppendSave(char **text);
int ExpTransfer_ReadSave(const char *tail, int restore);

#endif
