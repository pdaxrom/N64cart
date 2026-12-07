#pragma once

#include <stdbool.h>

void usbd_start(void);
void usbd_finish(void);
void usbd_complete_pending_spi_mode(void);
bool usbd_can_mask_irq(void);
