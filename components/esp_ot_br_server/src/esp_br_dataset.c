#include "esp_br_dataset.h"

#include <stdio.h>
#include "nvs.h"
#include "openthread/platform/settings.h"

otError esp_br_read_active_dataset(otInstance *instance, otOperationalDatasetTlvs *tlvs)
{
    otError error = otDatasetGetActiveTlvs(instance, tlvs);
    if (error == OT_ERROR_NONE) {
        otOperationalDataset parsed;
        if (!tlvs->mLength || otDatasetParseTlvs(tlvs, &parsed) != OT_ERROR_NONE) {
            return OT_ERROR_PARSE;
        }
        return OT_ERROR_NONE;
    }
    if (error != OT_ERROR_NOT_FOUND) {
        return error;
    }

    // IDF 5.5.4 otPlatSettingsGet masks lookup and blob read failures as
    // NOT_FOUND. Cross-check the singleton key written by otPlatSettingsSet
    // in the default "nvs" partition configured in esp_ot_config.h.
    nvs_handle_t handle;
    esp_err_t status = nvs_open("openthread", NVS_READONLY, &handle);
    if (status == ESP_ERR_NVS_NOT_FOUND) {
        return OT_ERROR_NOT_FOUND; // No namespace on blank NVS.
    }
    if (status != ESP_OK) {
        return OT_ERROR_FAILED;
    }
    char key[7];
    snprintf(key, sizeof(key), "OT%02x00", (unsigned)OT_SETTINGS_KEY_ACTIVE_DATASET);
    status = nvs_find_key(handle, key, NULL);
    nvs_close(handle);
    return status == ESP_ERR_NVS_NOT_FOUND ? OT_ERROR_NOT_FOUND : OT_ERROR_FAILED;
}
