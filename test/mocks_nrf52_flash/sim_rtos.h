// #2946: the few FreeRTOS, SoftDevice and Arduino names the nRF52 flash driver uses,
// backed by the simulation in flash_sim.h. Usable from C and C++.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SimSem* SemaphoreHandle_t;
typedef struct { void* unused; } StaticSemaphore_t;

#define portMAX_DELAY 0xffffffffu
#define pdTRUE 1
#define pdFALSE 0
// Only one simulated task runs at a time, so there is nothing to shut out.
#define taskENTER_CRITICAL() ((void)0)
#define taskEXIT_CRITICAL() ((void)0)

SemaphoreHandle_t xSemaphoreCreateBinary(void);
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t* storage);
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* storage);
int xSemaphoreTake(SemaphoreHandle_t sem, uint32_t ticks);
int xSemaphoreGive(SemaphoreHandle_t sem);
void delay(uint32_t ms);
uint32_t millis(void);

#define NRF_SUCCESS 0u
#define NRF_ERROR_TIMEOUT 13u
#define NRF_ERROR_INVALID_ADDR 16u
#define NRF_ERROR_BUSY 17u
#define NRF_EVT_FLASH_OPERATION_SUCCESS 2u
#define NRF_EVT_FLASH_OPERATION_ERROR 3u

uint32_t sd_softdevice_is_enabled(uint8_t* enabled);
uint32_t sd_flash_page_erase(uint32_t page);
uint32_t sd_flash_write(uint32_t* dst, uint32_t const* src, uint32_t words);

// Board addresses are not host addresses, so reads of flash go through these.
void* sim_memcpy(void* dst, void const* src, size_t len);
int sim_memcmp(void const* a, void const* b, size_t len);

#ifdef __cplusplus
}
#endif
