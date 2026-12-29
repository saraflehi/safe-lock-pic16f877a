# Digital Combination Safe Lock

Keypad safe lock with a solenoid, built with the PIC16F877A and written in C (MPLAB X, XC8). Final project for the Microprocessors course, Istanbul Medipol University, Fall 2026.

## How it works

- Type the 4-digit code and press `#`. The first code is `1234`.
- `*` clears the entry.
- An entry that is not finished is cancelled after 5 seconds.
- After 3 wrong codes the keypad is blocked for 30 seconds.
- When the lock is open, press `*`, type a new 4-digit code and press `#` to change the code.
- The system goes back to locked 5 seconds after opening.
- The emergency button opens the lock at any time and sounds the alarm. Reset is needed after it.

## Peripherals

| Peripheral | Use |
|---|---|
| GPIO | Keypad, LCD, LEDs, solenoid driver |
| Timer1 | Entry timeout, relock and lockout time |
| EEPROM | Stores the code when the power is off |
| PWM (CCP1, Timer2) | Buzzer tones |
| INT (RB0) | Emergency button |

## Pins

| Pin | Connected to |
|---|---|
| RA0 to RA3 | Keypad rows (external pull-ups) |
| RC4 to RC6 | Keypad columns |
| RB0 | Emergency button, active low |
| RC0 | MOSFET gate for the solenoid (with flyback diode) |
| RC1, RC3 | Red LED, green LED |
| RC2 | Buzzer |
| RD0, RD1, RD4 to RD7 | LCD RS, EN, D4 to D7 |

Crystal: 20 MHz.

## Build

Open the project in MPLAB X, choose the PIC16F877A and the XC8 compiler, add `TestMainCode.c` and build.

## Team

- Mohamed Rayen Sassi: hardware
- Fayrouz Mejdoub: software
- Sara Flahi: testing
