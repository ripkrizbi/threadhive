/*
 * Transactional active dataset replacement (issue #1).
 *
 * A single NVS blob holds the prior dataset and a state. It is PENDING from
 * before the first mutation until the candidate has been read back and Thread
 * restarted. A PENDING blob found at boot means the change was interrupted,
 * so the prior dataset is put back before Thread starts. A COMMITTED blob is
 * only a backup of the replaced dataset.
 *
 * The marker matters because OpenThread's own save is not atomic. It destroys
 * the stored Network Key and PSKc, imports the new ones into PSA storage and
 * then writes the remaining TLVs. The blob therefore keeps the complete prior
 * dataset, including both keys.
 *
 * A reset between the two imports leaves the old TLVs with only one key. While
 * the instance is created, OpenThread reads that record, imports both keys
 * again and asserts because one exists, on every boot. The unfinished record is
 * therefore erased before the instance is created. It stays absent until the
 * restore has imported both keys, so an interrupted restore can be repeated.
 *
 * The blob lives in the OpenThread settings namespace so that every settings
 * wipe, including the CLI factory reset, also removes it. Its key cannot match
 * the "OTxxyy" pattern used by the settings port.
 */
#include "esp_br_dataset.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "openthread/instance.h"
#include "openthread/ip6.h"
#include "openthread/link.h"
#include "openthread/platform/settings.h"
#include "openthread/thread.h"
#include "psa/crypto.h"

#define DATASET_TAG "br_dataset"
#define TXN_NAMESPACE "openthread"
#define TXN_KEY "br_txn"
#define TXN_VERSION 1
// OpenThread asserts when a settings or key write fails. Refuse a change that
// could run out of space halfway. One change writes fewer than 40 entries.
#define NVS_MIN_FREE_ENTRIES 64

enum { TXN_PENDING = 1, TXN_COMMITTED = 2 };

typedef struct {
    uint8_t version;
    uint8_t state;
    uint8_t had_previous;
    uint8_t length;
    uint8_t tlvs[OT_OPERATIONAL_DATASET_MAX_LENGTH];
} txn_t;

// Too large to stack repeatedly. Protected by the OpenThread lock.
static txn_t s_txn;

static const struct {
    uint8_t type;
    const char *name;
} s_required[] = {
    {OT_MESHCOP_TLV_ACTIVETIMESTAMP, "Active Timestamp"},
    {OT_MESHCOP_TLV_NETWORKNAME, "Network Name"},
    {OT_MESHCOP_TLV_EXTPANID, "Extended PAN ID"},
    {OT_MESHCOP_TLV_PANID, "PAN ID"},
    {OT_MESHCOP_TLV_CHANNEL, "Channel"},
    {OT_MESHCOP_TLV_CHANNELMASK, "Channel Mask"},
    {OT_MESHCOP_TLV_NETWORKKEY, "Network Key"},
    {OT_MESHCOP_TLV_PSKC, "PSKc"},
    {OT_MESHCOP_TLV_MESHLOCALPREFIX, "Mesh-Local Prefix"},
    {OT_MESHCOP_TLV_SECURITYPOLICY, "Security Policy"},
};
#define REQUIRED_COUNT (sizeof(s_required) / sizeof(s_required[0]))

static otError reject(char *message, const char *text)
{
    snprintf(message, ESP_BR_DATASET_MESSAGE_SIZE, "%s", text);
    return OT_ERROR_INVALID_ARGS;
}

static otError reject_type(char *message, const char *problem, uint8_t type)
{
    for (size_t i = 0; i < REQUIRED_COUNT; i++) {
        if (s_required[i].type == type) {
            snprintf(message, ESP_BR_DATASET_MESSAGE_SIZE, "%s field: %s", problem, s_required[i].name);
            return OT_ERROR_INVALID_ARGS;
        }
    }
    snprintf(message, ESP_BR_DATASET_MESSAGE_SIZE, "%s field: TLV type %u", problem, type);
    return OT_ERROR_INVALID_ARGS;
}

static int nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

bool esp_br_dataset_has_network_key(const otOperationalDatasetTlvs *tlvs)
{
    static const otNetworkKey zero;
    otOperationalDataset parsed;

    return otDatasetParseTlvs(tlvs, &parsed) == OT_ERROR_NONE && parsed.mComponents.mIsNetworkKeyPresent &&
           memcmp(&parsed.mNetworkKey, &zero, sizeof(zero)) != 0;
}

otError esp_br_dataset_decode(const char *hex, otOperationalDatasetTlvs *tlvs, char message[ESP_BR_DATASET_MESSAGE_SIZE])
{
    size_t length = hex ? strlen(hex) : 0;

    memset(tlvs, 0, sizeof(*tlvs));
    if (!length) {
        return reject(message, "Dataset is empty");
    }
    if (length % 2) {
        return reject(message, "Dataset has an odd number of hexadecimal characters");
    }
    if (length > 2 * sizeof(tlvs->mTlvs)) {
        return reject(message, "Dataset is longer than 254 bytes");
    }
    for (size_t i = 0; i < length; i += 2) {
        int high = nibble(hex[i]), low = nibble(hex[i + 1]);
        if (high < 0 || low < 0) {
            memset(tlvs, 0, sizeof(*tlvs));
            return reject(message, "Dataset contains a non-hexadecimal character");
        }
        tlvs->mTlvs[i / 2] = (uint8_t)(high << 4 | low);
    }
    tlvs->mLength = length / 2;
    return OT_ERROR_NONE;
}

otError esp_br_dataset_check(otInstance *instance,
                             const otOperationalDatasetTlvs *tlvs,
                             char message[ESP_BR_DATASET_MESSAGE_SIZE])
{
    otOperationalDataset parsed;
    uint8_t seen[32] = {0};

    if (!tlvs->mLength || tlvs->mLength > sizeof(tlvs->mTlvs)) {
        return reject(message, "Dataset is empty or too long");
    }
    for (size_t offset = 0; offset < tlvs->mLength;) {
        size_t left = tlvs->mLength - offset;
        uint8_t type = tlvs->mTlvs[offset];
        if (left < 2 || tlvs->mTlvs[offset + 1] > left - 2) {
            return reject(message, "Dataset is truncated");
        }
        size_t size = 2 + tlvs->mTlvs[offset + 1];
        if (type == OT_MESHCOP_TLV_PENDINGTIMESTAMP || type == OT_MESHCOP_TLV_DELAYTIMER) {
            return reject(message, "This is a pending dataset; an active dataset is required");
        }
        if (seen[type / 8] & 1 << type % 8) {
            return reject_type(message, "Duplicate", type);
        }
        seen[type / 8] |= 1 << type % 8;

        // Parse each TLV alone so that an error can name its field.
        otOperationalDatasetTlvs one = {.mLength = size};
        memcpy(one.mTlvs, &tlvs->mTlvs[offset], size);
        if (otDatasetParseTlvs(&one, &parsed) != OT_ERROR_NONE ||
            (type == OT_MESHCOP_TLV_PSKC && size != 2 + OT_PSKC_MAX_SIZE)) {
            return reject_type(message, "Invalid", type);
        }
        offset += size;
    }
    for (size_t i = 0; i < REQUIRED_COUNT; i++) {
        uint8_t type = s_required[i].type;
        if (!(seen[type / 8] & 1 << type % 8)) {
            return reject_type(message, "Missing", type);
        }
    }
    if (!otDatasetIsValid(tlvs, true) || otDatasetParseTlvs(tlvs, &parsed) != OT_ERROR_NONE) {
        return reject(message, "Dataset is not a valid active dataset");
    }
    if (!esp_br_dataset_has_network_key(tlvs)) {
        return reject_type(message, "Invalid", OT_MESHCOP_TLV_NETWORKKEY);
    }
    if (parsed.mPanId == 0xffff) {
        return reject_type(message, "Invalid", OT_MESHCOP_TLV_PANID);
    }
    if (parsed.mMeshLocalPrefix.m8[0] != 0xfd) {
        return reject_type(message, "Invalid", OT_MESHCOP_TLV_MESHLOCALPREFIX);
    }
    if (parsed.mChannel > 31 || !(otLinkGetSupportedChannelMask(instance) & UINT32_C(1) << parsed.mChannel)) {
        return reject(message, "Channel is not supported by this radio");
    }
    if (!parsed.mComponents.mIsChannelMaskPresent || !(parsed.mChannelMask & UINT32_C(1) << parsed.mChannel)) {
        return reject(message, "Channel is not included in the Channel Mask");
    }
    message[0] = '\0';
    return OT_ERROR_NONE;
}

otError esp_br_dataset_revision(const otOperationalDatasetTlvs *tlvs, char revision[ESP_BR_DATASET_REVISION_SIZE])
{
    uint8_t hash[32];
    size_t length = 0;

    revision[0] = '\0';
    if (psa_crypto_init() != PSA_SUCCESS ||
        psa_hash_compute(PSA_ALG_SHA_256, tlvs->mTlvs, tlvs->mLength, hash, sizeof(hash), &length) != PSA_SUCCESS ||
        length != sizeof(hash)) {
        return OT_ERROR_FAILED;
    }
    for (size_t i = 0; i < (ESP_BR_DATASET_REVISION_SIZE - 1) / 2; i++) {
        snprintf(&revision[i * 2], 3, "%02x", hash[i]);
    }
    return OT_ERROR_NONE;
}

static esp_err_t txn_load(txn_t *txn)
{
    nvs_handle_t handle;
    size_t size = sizeof(*txn);

    memset(txn, 0, sizeof(*txn));
    esp_err_t status = nvs_open(TXN_NAMESPACE, NVS_READONLY, &handle);
    if (status != ESP_OK) {
        return status;
    }
    status = nvs_get_blob(handle, TXN_KEY, txn, &size);
    nvs_close(handle);
    if (status != ESP_OK) {
        return status;
    }
    bool valid = size == sizeof(*txn) && txn->version == TXN_VERSION && txn->length <= sizeof(txn->tlvs) &&
                 (txn->state == TXN_PENDING || txn->state == TXN_COMMITTED) &&
                 (txn->had_previous ? txn->length > 0 : txn->length == 0);
    return valid ? ESP_OK : ESP_FAIL;
}

// NULL erases the record.
static esp_err_t txn_store(const txn_t *txn)
{
    nvs_handle_t handle;
    esp_err_t status = nvs_open(TXN_NAMESPACE, NVS_READWRITE, &handle);

    if (status != ESP_OK) {
        return status;
    }
    status = txn ? nvs_set_blob(handle, TXN_KEY, txn, sizeof(*txn)) : nvs_erase_key(handle, TXN_KEY);
    if (status == ESP_OK) {
        status = nvs_commit(handle);
    }
    nvs_close(handle);
    return !txn && status == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : status;
}

static void txn_previous(const txn_t *txn, otOperationalDatasetTlvs *tlvs)
{
    memset(tlvs, 0, sizeof(*tlvs));
    memcpy(tlvs->mTlvs, txn->tlvs, txn->length);
    tlvs->mLength = txn->length;
}

// Setter success does not prove persistence, so compare what storage returns.
static bool stored_matches(otInstance *instance, const otOperationalDatasetTlvs *expected)
{
    otOperationalDatasetTlvs stored;
    otError error = esp_br_read_active_dataset(instance, &stored);

    if (!expected->mLength) {
        return error == OT_ERROR_NOT_FOUND;
    }
    return error == OT_ERROR_NONE && otDatasetTlvsCompare(&stored, expected);
}

// Put the prior dataset back. An empty dataset deletes the active record.
static otError txn_restore(otInstance *instance, const txn_t *txn)
{
    otOperationalDatasetTlvs previous;

    txn_previous(txn, &previous);
    // Skip a needless write; it may be what failed in the first place.
    if (!stored_matches(instance, &previous)) {
        otError error = otDatasetSetActiveTlvs(instance, &previous);
        if (error != OT_ERROR_NONE) {
            return error;
        }
        if (!stored_matches(instance, &previous)) {
            return OT_ERROR_FAILED;
        }
    }
    return txn_store(NULL) == ESP_OK ? OT_ERROR_NONE : OT_ERROR_FAILED;
}

void esp_br_dataset_prepare_recovery(void)
{
    nvs_handle_t handle;
    char key[7]; // As written by otPlatSettingsSet; see esp_br_read_active_dataset().

    if (txn_load(&s_txn) != ESP_OK || s_txn.state != TXN_PENDING) {
        return;
    }
    snprintf(key, sizeof(key), "OT%02x00", (unsigned)OT_SETTINGS_KEY_ACTIVE_DATASET);
    esp_err_t status = nvs_open(TXN_NAMESPACE, NVS_READWRITE, &handle);
    if (status == ESP_OK) {
        status = nvs_erase_key(handle, key);
        if (status == ESP_OK) {
            status = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    // On failure continue: only one of the interrupted states is unsafe, and the
    // reset it causes repeats this step.
    if (status != ESP_OK && status != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(DATASET_TAG, "Unfinished dataset could not be removed (%d)", status);
    }
}

otError esp_br_dataset_recover(otInstance *instance)
{
    otOperationalDatasetTlvs active;
    esp_err_t status = txn_load(&s_txn);

    if (status == ESP_ERR_NVS_NOT_FOUND || (status == ESP_OK && s_txn.state == TXN_COMMITTED)) {
        return OT_ERROR_NONE;
    }
    if (status != ESP_OK) {
        // Without the record an interruption cannot be ruled out. Continue only
        // with a complete dataset; never let an absent one become a new network.
        ESP_LOGE(DATASET_TAG, "Dataset recovery record is unreadable (%d)", status);
        return esp_br_read_active_dataset(instance, &active) == OT_ERROR_NONE &&
                       otDatasetIsValid(&active, true) && esp_br_dataset_has_network_key(&active)
                   ? OT_ERROR_NONE
                   : OT_ERROR_FAILED;
    }
    ESP_LOGW(DATASET_TAG, "Undoing an interrupted dataset change");
    return txn_restore(instance, &s_txn);
}

otError esp_br_dataset_previous(otOperationalDatasetTlvs *tlvs)
{
    esp_err_t status = txn_load(&s_txn);

    memset(tlvs, 0, sizeof(*tlvs));
    if (status != ESP_OK) {
        return status == ESP_ERR_NVS_NOT_FOUND ? OT_ERROR_NOT_FOUND : OT_ERROR_FAILED;
    }
    if (s_txn.state == TXN_PENDING) {
        return OT_ERROR_INVALID_STATE;
    }
    if (!s_txn.had_previous) {
        return OT_ERROR_NOT_FOUND;
    }
    txn_previous(&s_txn, tlvs);
    return OT_ERROR_NONE;
}

static otError conflict(esp_br_dataset_result_t *result, otError error, const char *text)
{
    snprintf(result->message, sizeof(result->message), "%s", text);
    return error;
}

otError esp_br_dataset_apply(otInstance *instance,
                             const otOperationalDatasetTlvs *candidate,
                             esp_br_dataset_mode_t mode,
                             const char *revision,
                             esp_br_dataset_result_t *result)
{
    otOperationalDatasetTlvs other;
    char current_revision[ESP_BR_DATASET_REVISION_SIZE];
    bool start = mode != ESP_BR_DATASET_WRITE;
    bool thread_was_enabled = otThreadGetDeviceRole(instance) != OT_DEVICE_ROLE_DISABLED;
    bool ip6_was_enabled = otIp6IsEnabled(instance);
    otError error;

    result->outcome = ESP_BR_DATASET_REJECTED;
    error = esp_br_dataset_check(instance, candidate, result->message);
    if (error != OT_ERROR_NONE) {
        return error;
    }
    if (!start && thread_was_enabled) {
        return conflict(result, OT_ERROR_INVALID_STATE, "Thread must be disabled first");
    }
    if (txn_load(&s_txn) == ESP_OK && s_txn.state == TXN_PENDING) {
        return conflict(result, OT_ERROR_INVALID_STATE, "An unfinished dataset change needs a reboot first");
    }
    // A stored pending dataset would later overwrite the candidate.
    if (otDatasetGetPendingTlvs(instance, &other) != OT_ERROR_NOT_FOUND) {
        return conflict(result, OT_ERROR_INVALID_STATE, "A pending dataset change is in progress; try again later");
    }

    error = esp_br_read_active_dataset(instance, &other);
    if (error != OT_ERROR_NONE && error != OT_ERROR_NOT_FOUND) {
        return conflict(result, OT_ERROR_FAILED, "Current dataset storage cannot be verified; nothing was changed");
    }
    bool exists = error == OT_ERROR_NONE;
    if (mode == ESP_BR_DATASET_JOIN && exists) {
        return conflict(result, OT_ERROR_INVALID_STATE, "An active dataset exists; explicit replacement is required");
    }
    if (mode == ESP_BR_DATASET_REPLACE &&
        (!exists || !revision || esp_br_dataset_revision(&other, current_revision) != OT_ERROR_NONE ||
         strcmp(revision, current_revision) != 0)) {
        return conflict(result, OT_ERROR_INVALID_STATE, "Current dataset differs from the one confirmed; check again");
    }

    nvs_stats_t stats;
    if (nvs_get_stats(NULL, &stats) != ESP_OK || stats.available_entries < NVS_MIN_FREE_ENTRIES) {
        return conflict(result, OT_ERROR_NO_BUFS, "Not enough free storage to change the dataset safely");
    }

    memset(&s_txn, 0, sizeof(s_txn));
    s_txn.version = TXN_VERSION;
    s_txn.state = TXN_PENDING;
    if (exists) {
        s_txn.had_previous = 1;
        s_txn.length = other.mLength;
        memcpy(s_txn.tlvs, other.mTlvs, other.mLength);
    }
    txn_t *txn = &s_txn;
    if (txn_store(txn) != ESP_OK || txn_load(txn) != ESP_OK || txn->state != TXN_PENDING ||
        txn->length != (exists ? other.mLength : 0) || memcmp(txn->tlvs, other.mTlvs, txn->length) != 0) {
        txn_store(NULL);
        return conflict(result, OT_ERROR_FAILED, "Current dataset could not be backed up; nothing was changed");
    }

    // From here every failure must roll back.
    const char *failure = "Thread could not be stopped";
    error = OT_ERROR_FAILED;
    if (start && (otThreadSetEnabled(instance, false) != OT_ERROR_NONE ||
                  otIp6SetEnabled(instance, false) != OT_ERROR_NONE)) {
        goto rollback;
    }
    failure = "Dataset could not be stored";
    if (otDatasetSetActiveTlvs(instance, candidate) != OT_ERROR_NONE || !stored_matches(instance, candidate)) {
        goto rollback;
    }
    failure = "Thread could not be started";
    if (start && (otIp6SetEnabled(instance, true) != OT_ERROR_NONE ||
                  otThreadSetEnabled(instance, true) != OT_ERROR_NONE)) {
        goto rollback;
    }
    failure = "Dataset change could not be committed";
    txn->state = TXN_COMMITTED;
    if (txn_store(txn) != ESP_OK) {
        goto rollback;
    }
    result->outcome = ESP_BR_DATASET_APPLIED;
    snprintf(result->message, sizeof(result->message), "Dataset stored and verified");
    ESP_LOGI(DATASET_TAG, "Active dataset stored and verified");
    return OT_ERROR_NONE;

rollback:
    if (start) {
        otThreadSetEnabled(instance, false);
        otIp6SetEnabled(instance, false);
    }
    // Never write under a running stack; the pending marker survives for the next boot.
    bool restored = otThreadGetDeviceRole(instance) == OT_DEVICE_ROLE_DISABLED &&
                    txn_restore(instance, txn) == OT_ERROR_NONE;
    txn_previous(txn, &other);
    if (start && exists && stored_matches(instance, &other)) {
        if (ip6_was_enabled) {
            otIp6SetEnabled(instance, true);
        }
        if (thread_was_enabled) {
            otThreadSetEnabled(instance, true);
        }
    }
    result->outcome = restored ? ESP_BR_DATASET_ROLLED_BACK : ESP_BR_DATASET_RECOVERY_PENDING;
    snprintf(result->message, sizeof(result->message), "%s; %s", failure,
             restored ? "the previous dataset was restored" : "reboot to finish recovery");
    ESP_LOGE(DATASET_TAG, "%s", result->message);
    return error;
}
