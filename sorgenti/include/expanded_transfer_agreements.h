#ifndef EXPANDED_TRANSFER_AGREEMENTS_H
#define EXPANDED_TRANSFER_AGREEMENTS_H

#include <stdint.h>
#include <stddef.h>

typedef enum {
    EXP_LOAN_NONE, EXP_LOAN_STRAIGHT, EXP_LOAN_OPTION, EXP_LOAN_OBLIGATION
} ExpTransferLoanKind;

typedef enum {
    EXP_LOAN_ALWAYS, EXP_LOAN_APPEARANCES, EXP_LOAN_GOALS, EXP_LOAN_TROPHIES, EXP_LOAN_POSITION
} ExpTransferLoanCondition;

typedef struct {
    int32_t end_day;
    uint32_t buyout, competition, threshold;
    uint8_t kind, condition, option_exercised;
    uint8_t resolution; /* ExpTransferLoanOutcome once the roster/ownership update succeeds */
    int32_t resolved_day;
    uint32_t stat_at_arrival, stat_at_expiry;
    uint8_t stat_snapshots;
} ExpTransferLoanTerms;

typedef enum {
    EXP_LOAN_WAIT, EXP_LOAN_RETURN, EXP_LOAN_BUYOUT, EXP_LOAN_RETIRED
} ExpTransferLoanOutcome;

typedef struct {
    uint32_t player;
    uint16_t seller, buyer;
    uint32_t fee;
    int32_t signed_day, arrival_day;
    int32_t completed_day; /* -1 until the roster change succeeds */
    ExpTransferLoanTerms loan;
} ExpandedTransferAgreement;

enum { EXP_TRANSFER_ROSTER_LIMIT = 30 };
size_t ExpTransfer_Count(void);
size_t ExpTransfer_PendingArrivals(uint16_t buyer);
/* Admission of a new player must preserve slots reserved by signed deals. */
int ExpTransfer_HasUnreservedSlot(uint16_t club, unsigned occupied);
int32_t ExpTransfer_NextArrival(void);
int32_t ExpTransfer_NextLoanEnd(void);
int ExpTransfer_AddPending(ExpandedTransferAgreement agreement, unsigned occupied);
int ExpTransfer_HasSaveData(void);
/* Candidates are a stable draw from seed; used_mask records accepted promotions. */
typedef struct {
    uint32_t seed;
    int32_t closes;
    uint8_t count, used_mask;
} ExpAcademyBatch;
int ExpAcademy_SetBatch(uint16_t club, ExpAcademyBatch batch);
int ExpAcademy_OpenBatch(uint16_t club, int32_t today, ExpAcademyBatch *batch);
int ExpTransfer_GetClubBalance(uint16_t club, int32_t *balance);
void ExpTransfer_SetClubBalance(uint16_t club, int32_t balance);
const ExpandedTransferAgreement *ExpTransfer_At(size_t index);
int ExpTransfer_Add(ExpandedTransferAgreement agreement);
uint32_t ExpTransfer_ListedPlayer(uint16_t club);
void ExpTransfer_SetListedPlayer(uint16_t club, uint32_t player);
int ExpTransfer_BaseRosterChanged(uint16_t club);
void ExpTransfer_MarkBaseRosterChanged(uint16_t club);
void ExpTransfer_Reset(void);
int ExpTransfer_SignPurchase(ExpandedTransferAgreement agreement, unsigned occupied,
                             int32_t buyerBalance, int32_t sellerBalance);
int ExpTransfer_CompletePurchase(size_t index, int32_t day);
int ExpTransfer_LoanStatAtExpiry(size_t index, int32_t day, uint32_t *value);
int ExpTransfer_CompleteLoan(size_t index, int32_t day, ExpTransferLoanOutcome outcome);
int ExpTransfer_ExerciseOption(size_t index, uint16_t borrower, int32_t day);
/* The result is resolved once the competition or stat coverage is final. */
ExpTransferLoanOutcome ExpTransfer_ResolveLoan(const ExpandedTransferAgreement *agreement,
                                                int32_t today, int known, uint32_t value);
void ExpTransfer_PruneHistory(int32_t first_day);

/* The optional CAR tail is appended to the existing atomic save. */
int ExpTransfer_AppendSave(char **text);
int ExpTransfer_ReadSave(const char *tail, int restore);

#endif
