#pragma once

#include "openthread/dataset.h"

// Caller holds the OpenThread lock. NOT_FOUND means confirmed storage absence.
otError esp_br_read_active_dataset(otInstance *instance, otOperationalDatasetTlvs *tlvs);
