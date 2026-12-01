// 三个按键：音量+、音量-、RESET。按下为低电平（内部上拉，另一端接 GND）。
#pragma once

void buttonsBegin();

// 在 loop() 里高频调用（非阻塞）
void buttonsPoll();
