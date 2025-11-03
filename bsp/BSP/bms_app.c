#include "bms_app.h"

void BMS_Init(void)
{
    I2C_BusInitialize();
    BQ_Init();
}


