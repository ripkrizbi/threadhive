#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "openthread/dataset.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_BR_DATASET_REVISION_SIZE 17
#define ESP_BR_DATASET_MESSAGE_SIZE 96

typedef enum {
    ESP_BR_DATASET_JOIN,    // Requires confirmed absence of an active dataset. Starts Thread.
    ESP_BR_DATASET_REPLACE, // Requires the revision of the current dataset. Starts Thread.
    ESP_BR_DATASET_WRITE,   // REST PUT with Thread already disabled. Leaves it disabled.
} esp_br_dataset_mode_t;

typedef enum {
    ESP_BR_DATASET_REJECTED,         // The active dataset and Thread state were not touched.
    ESP_BR_DATASET_APPLIED,          // Written, read back and committed. Says nothing about attachment.
    ESP_BR_DATASET_ROLLED_BACK,      // Failed. The prior dataset (or its absence) was verified; Thread state restore attempted.
    ESP_BR_DATASET_RECOVERY_PENDING, // Failed and rollback is incomplete. The next boot retries it.
} esp_br_dataset_outcome_t;

typedef struct {
    esp_br_dataset_outcome_t outcome;
    char message[ESP_BR_DATASET_MESSAGE_SIZE]; // Never contains dataset values.
} esp_br_dataset_result_t;

// Every function taking an instance requires the OpenThread lock.

// NOT_FOUND means confirmed storage absence.
otError esp_br_read_active_dataset(otInstance *instance, otOperationalDatasetTlvs *tlvs);

// False for an absent or all-zero Network Key. OpenThread keeps this key in PSA
// storage and reads zeros when it is lost, so such a dataset must not be used.
bool esp_br_dataset_has_network_key(const otOperationalDatasetTlvs *tlvs);

// Strict hexadecimal decoding. Touches no runtime state.
otError esp_br_dataset_decode(const char *hex, otOperationalDatasetTlvs *tlvs, char message[ESP_BR_DATASET_MESSAGE_SIZE]);

// Check that TLVs form a complete, usable active dataset. Touches no runtime state.
otError esp_br_dataset_check(otInstance *instance,
                             const otOperationalDatasetTlvs *tlvs,
                             char message[ESP_BR_DATASET_MESSAGE_SIZE]);

// Non-reversible identifier that binds a confirmation to the dataset shown to the user.
otError esp_br_dataset_revision(const otOperationalDatasetTlvs *tlvs, char revision[ESP_BR_DATASET_REVISION_SIZE]);

// Validate, back up, write, read back and commit. Rolls back on failure.
otError esp_br_dataset_apply(otInstance *instance,
                             const otOperationalDatasetTlvs *candidate,
                             esp_br_dataset_mode_t mode,
                             const char *revision,
                             esp_br_dataset_result_t *result);

// Dataset replaced by the last committed change. INVALID_STATE means an unfinished change awaits a reboot.
otError esp_br_dataset_previous(otOperationalDatasetTlvs *tlvs);

// Make an interrupted change safe for OpenThread to read. Uses only NVS. Call
// after NVS is ready and before the OpenThread instance is created.
void esp_br_dataset_prepare_recovery(void);

// Undo a change interrupted by a reset. Call before Thread starts.
otError esp_br_dataset_recover(otInstance *instance);

#ifdef __cplusplus
}
#endif
