#pragma once
int acpi_init(void);
int acpi_poweroff(void);
uint32_t acpi_pmtmr(void);
void     acpi_udelay(uint32_t us);
int acpi_reset(void);