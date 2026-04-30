#ifndef __SENSOR_H__
#define __SENSOR_H__

#include "stm32g4xx_hal.h"
#include "FreeRTOS.h"

typedef struct {
    float tds_Value;
    float temp;
    float TU_Value;
    float pH_Value;
} SensorData;

typedef struct {
    float temp_threshold;
    float pH_threshold;
    float tds_threshold;
    float TU_threshold;
} SensorThresholds;

extern SensorData sensorData;
extern volatile SensorThresholds sensorThresholds;
extern uint16_t adc_value[3];

void sensor_init(void);
void TU_Value_Conversion(void);
void ph_value(void);
void tds_value(void);
void temp_read(void);

#endif
