// MULTI-RAW program on the EverDrive: empty variant for builds without that part.
#include "basis/app_sitzung.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace basis {

bool AppHoeren(Leitung&, int ms) {
    vTaskDelay(pdMS_TO_TICKS(ms));
    return false;
}
void AppBedienen(Leitung&, bool, uint32_t) {}
void AppEinrichtung(const NeuesGeraet&, const Zugang&) {}

}  // namespace basis
