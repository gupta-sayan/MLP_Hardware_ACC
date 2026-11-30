#include <stdint.h>
#include "xil_printf.h"
#include "xgpio.h"

#define SW_BTN_CHANNEL 1
#define LED_CHANNEL 2

int main() {
  XGpio gpio;
  uint32_t prev_btn = 0;

  XGpio_Initialize(&gpio, 0x40000000);
  XGpio_SetDataDirection(&gpio, SW_BTN_CHANNEL, 0xFFFFFFFF);
  XGpio_SetDataDirection(&gpio, LED_CHANNEL, 0x00000000);

  xil_printf("Welcome to ECE 695R!\r\n");

  while (1) {
    uint32_t in = XGpio_DiscreteRead(&gpio, SW_BTN_CHANNEL);
    uint32_t sw = in & 0xFFFF;
    uint32_t btn = (in >> 16) & 0x000F;

    XGpio_DiscreteWrite(&gpio, LED_CHANNEL, sw);

    /* Detect rising edges */
    uint32_t pressed = btn & ~prev_btn;
    for (int i = 0; i < 4; i++) {
      if (pressed & (1 << i)) {
        xil_printf("Button %d pressed\r\n", i);
      }
    }
    prev_btn = btn;
  }

  return 0;
}
