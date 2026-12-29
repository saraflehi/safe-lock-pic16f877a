/*
 digital combination safe lock, PIC16F877A, 20 MHz crystal, XC8

 how it works (short):
 - the main loop reads the keypad and checks the timeouts
 - the interrupt only sets a flag (emergency) or counts time (timer1)
 - the state variable says where we are: locked, entering, unlocked, lockout, change code

 pins:
 RA0-RA3 keypad rows (inputs)      RC4-RC6 keypad columns
 RB0 emergency button (INT)        RC0 mosfet for the solenoid
 RC1 red led   RC3 green led       RC2 buzzer (CCP1 pwm)
 RD0 lcd RS    RD1 lcd EN          RD4-RD7 lcd data
*/

#include <xc.h>

#define _XTAL_FREQ 20000000UL  // xc8 needs this to calculate __delay_ms and __delay_us

#pragma config FOSC = HS  // high speed crystal, used for more than 4 MHz
#pragma config WDTE = OFF  // no watchdog, or it would reset us in the long waits
#pragma config PWRTE = ON  // waits about 72 ms at power on so the voltage is stable
#pragma config BOREN = ON  // resets the pic if the voltage drops too low
#pragma config LVP = OFF  // low voltage programming off, so RB3 is a normal pin
#pragma config CPD = OFF  // eeprom is not read protected
#pragma config WRT = OFF
#pragma config CP = OFF  // program is not read protected

// Set to the lock's verified safe pulse duration.
// 0 = physical lock disabled.
#define LOCK_PULSE_MS 1000

// the button pulls RB0 to 0 when it is pressed
#define EMERGENCY PORTBbits.RB0

// times in seconds, counted by timer1
#define ENTRY_TIMEOUT 5
#define UNLOCK_TIME 5
#define LOCKOUT_TIME 30
#define MAX_TRIES 3

// states of the lock
// why numbers: every state gets a name, so the code is easy to read
#define LOCKED 0
#define ENTERING 1
#define UNLOCKED 2
#define LOCKOUT 3
#define CHANGE_CODE 4

// Password (first code, used only until one is saved in eeprom)
const char password[4] = {'1', '2', '3', '4'};

// Keypad layout
// row and column of the pressed key give the character
const char keypad[4][3] = {
    {'1', '2', '3'},
    {'4', '5', '6'},
    {'7', '8', '9'},
    {'*', '0', '#'}
};

// entered = what the user typed, count = how many digits so far
char entered[4];
unsigned char count = 0;

// volatile: this changes inside the interrupt, so the compiler must
// read it from memory every time and not keep an old copy
volatile unsigned char emergency_request = 0;

unsigned char state=LOCKED;
unsigned char wrong_count=0;
unsigned char too_long=0;  // more than 4 digits typed
char saved_code[4];        // code loaded from eeprom

volatile unsigned char timer_ticks=0;
volatile unsigned char timer_sec=0;


// ========================================
// EXTERNAL INTERRUPT
// ========================================

// why is the isr so short? it only sets a flag or counts.
// opening the lock takes 1 second, that is too long to stay in an interrupt.
// xc8 saves and restores the registers (context) by itself.
void __interrupt() ISR(void)
{
    // INTE = interrupt allowed, INTF = it happened (falling edge on RB0)
    if (INTCONbits.INTE && INTCONbits.INTF)
    {
        emergency_request = 1;
        INTCONbits.INTF = 0;  // clear the flag, or the interrupt comes again and again
    }

    // timer1 overflows every 100ms, 10 of them = 1 second
    if (PIR1bits.TMR1IF)
    {
        // load the start value again for the next 100 ms
        TMR1H=0x0B;
        TMR1L=0xDC;
        PIR1bits.TMR1IF=0;
        timer_ticks++;
        if (timer_ticks>=10)
        {
            timer_ticks=0;
            timer_sec++;
        }
    }
}


// ========================================
// TIMER1 - TIMEOUTS
// ========================================

// why timer1: it counts time in the background while we scan the keypad.
// 20 MHz / 4 = 5 MHz, prescaler 1:8 -> one count = 1.6 us
// 100 ms / 1.6 us = 62500 counts
// timer1 overflows at 65536, so we start from 65536 - 62500 = 3036 = 0x0BDC
void Timer1_Stop(void)
{
    T1CON=0x30;  // prescaler 1:8, timer off
}

// 65536-62500=3036=0x0BDC, 62500 x 1.6us = 100ms
void Timer1_Start(void)
{
    T1CON=0x30;
    TMR1H=0x0B;
    TMR1L=0xDC;
    PIR1bits.TMR1IF=0;
    timer_ticks=0;
    timer_sec=0;
    T1CON=0x31;
}


// ========================================
// EEPROM - CODE STORAGE
// ========================================

// why eeprom: ram is lost when the power goes off, eeprom is not.
// EEADR = address, EEDATA = the byte, EEPGD = 0 means data eeprom (not flash)
unsigned char EEPROM_Get(unsigned char address)
{
    EEADR=address;
    EECON1bits.EEPGD=0;
    EECON1bits.RD=1;
    return EEDATA;
}

void EEPROM_Put(unsigned char address, unsigned char value)
{
    unsigned char old_gie;

    EEADR=address;
    EEDATA=value;
    EECON1bits.EEPGD=0;
    // WREN = allow writing
    EECON1bits.WREN=1;

    // no interrupt allowed between 0x55 and 0xAA
    old_gie=INTCONbits.GIE;
    INTCONbits.GIE=0;
    // this 0x55, 0xAA sequence is fixed by microchip,
    // it protects the eeprom from writing by accident
    EECON2=0x55;
    EECON2=0xAA;
    EECON1bits.WR=1;
    if (old_gie)
        INTCONbits.GIE=1;

    // one write takes some ms, WR goes back to 0 when it is done
    while (EECON1bits.WR)
    {
    }
    EECON1bits.WREN=0;
}

// addresses 0-3 = code, address 4 = 0xA5 when a code was saved
// the marker at address 4 tells us if a code was already saved.
// a new chip has 0xFF everywhere, so the first time we save 1234.
void Code_Save(const char *code)
{
    unsigned char i;

    for (i=0; i<4; i++)
        EEPROM_Put(i, (unsigned char)code[i]);
    EEPROM_Put(4, 0xA5);
}

void Code_Load(void)
{
    unsigned char i;

    // new chip, eeprom is still empty
    if (EEPROM_Get(4)!=0xA5)
        Code_Save(password);

    for (i=0; i<4; i++)
        saved_code[i]=(char)EEPROM_Get(i);
}


// ========================================
// BUZZER - RC2 / PIC PIN 17
// ========================================

// CCP1CON = 0 turns pwm off, T2CON = 0 stops timer2
void Buzzer_Stop(void)
{
    CCP1CON = 0;
    T2CON = 0;
}

// why pwm: the hardware makes the square wave, we only choose the frequency.
// f = 20 MHz / (4 x 16 x (PR2 + 1))
// PR2 = 155 -> 2003 Hz (key)     PR2 = 103 -> 3005 Hz (success)
// PR2 = 207 -> 1502 Hz (error)   PR2 = 90  -> 3434 Hz (alarm)
void Buzzer_Tone(unsigned char period,
                 unsigned int duration_ms)
{
    unsigned int duty;

    CCP1CON = 0;
    T2CON = 0;
    TMR2 = 0;

    PR2 = period;

    // Approximately 50% duty cycle
    // full duty = 4 x (PR2 + 1), so half of it is 2 x (PR2 + 1)
    duty = 2u * ((unsigned int)period + 1u);

    // duty has 10 bits: the upper 8 go to CCPR1L, the lower 2 to CCP1CON
    CCPR1L = (unsigned char)(duty >> 2);

    // 0x0C = pwm mode
    CCP1CON = (unsigned char)(
        0x0C | ((duty & 3u) << 4)
    );

    // Timer2 prescaler 1:16
    T2CON = 0x07;

    while (duration_ms > 0)
    {
        __delay_ms(1);
        duration_ms--;
    }

    Buzzer_Stop();
}

void Buzzer_Key(void)
{
    Buzzer_Tone(155, 60);
}

void Buzzer_Success(void)
{
    Buzzer_Tone(155, 120);
    __delay_ms(50);
    Buzzer_Tone(103, 250);
}

void Buzzer_Error(void)
{
    Buzzer_Tone(207, 300);
}

void Buzzer_Emergency(void)
{
    unsigned char i;

    for (i = 0; i < 3; i++)
    {
        Buzzer_Tone(90, 200);
        __delay_ms(100);

        Buzzer_Tone(207, 200);
        __delay_ms(100);
    }
}


// ========================================
// LCD - 4 BIT MODE
// ========================================

// why 4 bit mode: it uses 4 data pins and not 8.
// one byte is sent as two halves (nibbles), the upper half first.
// rs = 0 is a command, rs = 1 is a character
void LCD_Nibble(unsigned char value,
                unsigned char rs)
{
    unsigned char data;

    data = ((value & 0x0F) << 4) | rs;

    PORTD = data;
    __delay_us(2);

    // pulse on EN (RD1): the lcd reads the data when EN goes down
    PORTD = data | 0x02;
    __delay_us(2);

    PORTD = data;
    __delay_us(50);
}

// commands need more time than characters, clear needs about 1.5 ms
void LCD_Cmd(unsigned char cmd)
{
    LCD_Nibble(cmd >> 4, 0);
    LCD_Nibble(cmd, 0);

    __delay_ms(2);
}

void LCD_Char(char data)
{
    LCD_Nibble((unsigned char)data >> 4, 1);
    LCD_Nibble((unsigned char)data, 1);
}

void LCD_String(const char *text)
{
    while (*text)
    {
        LCD_Char(*text);
        text++;
    }
}

// start sequence from the lcd datasheet: 0x03 three times, then 0x02 = 4 bit mode
void LCD_Init(void)
{
    __delay_ms(50);

    LCD_Nibble(0x03, 0);
    __delay_ms(5);

    LCD_Nibble(0x03, 0);
    __delay_us(150);

    LCD_Nibble(0x03, 0);
    LCD_Nibble(0x02, 0);

    LCD_Cmd(0x28);  // 4 bit, 2 lines
    LCD_Cmd(0x0C);  // display on, cursor off
    LCD_Cmd(0x06);  // cursor moves right after each character
    LCD_Cmd(0x01);  // clear the screen
}

// 0x80 = start of line 1, 0xC0 = start of line 2
void LCD_Message(const char *line1,
                 const char *line2)
{
    LCD_Cmd(0x01);
    LCD_Cmd(0x80);
    LCD_String(line1);

    LCD_Cmd(0xC0);
    LCD_String(line2);
}


// ========================================
// KEYPAD - 4 ROWS / 3 COLUMNS
// ========================================

// how the scan works: one column at a time is an output with 0.
// a pressed key connects this column to its row, so the row reads 0.
// the other columns stay inputs, so two pressed keys can not short two outputs.
// the rows need external pull up resistors because PORTA has none inside.
char Keypad_Scan(void)
{
    unsigned char row;
    unsigned char col;
    unsigned char rows;

    for (col = 0; col < 3; col++)
    {
        // Keep RC0-RC3 as outputs.
        // Select one keypad column as output.
        TRISC = (unsigned char)(
            0xF0 & ~(0x10u << col)
        );

        __delay_us(100);

        rows = PORTA & 0x0F;  // only RA0-RA3

        for (row = 0; row < 4; row++)
        {
            if ((rows & (1u << row)) == 0)
            {
                TRISC = 0xF0;
                return keypad[row][col];
            }
        }
    }

    TRISC = 0xF0;
    return 0;
}

// debounce: a key bounces for some ms, so we read it twice, 20 ms apart.
// then we wait for the release, so one press gives only one digit.
char Keypad_GetKey(void)
{
    char key;

    key = Keypad_Scan();

    if (key != 0)
    {
        __delay_ms(20);

        if (Keypad_Scan() != key)
            return 0;

        // Wait for release
        while (Keypad_Scan() != 0)
        {
            // a key that is held down must not block the emergency button
            if (emergency_request)
                return 0;
        }

        __delay_ms(20);

        return key;
    }

    return 0;
}


// ========================================
// LOCK CONTROL
// RC0 / PIC PIN 15
// ========================================

// RC0 goes to the gate of the mosfet, a pic pin gives only about 25 mA.
// the coil is on for only 1 second, so it does not get hot.
// the flyback diode is hardware, it protects the mosfet when the coil turns off.
void Solenoid_Pulse(void)
{
    unsigned int remaining = LOCK_PULSE_MS;

    PORTC = 0x09;  // RC0 ON, green LED ON

    while (remaining > 0)
    {
        __delay_ms(1);
        remaining--;
    }

    PORTC = 0x08;  // RC0 OFF, green LED ON
}

// back to the start: solenoid off, red led on, entry cleared
void Lock_System(void)
{
    // MOSFET OFF
    // Red LED ON
    // Green LED OFF
    PORTC = 0x02;

    count = 0;
    too_long=0;
    state=LOCKED;
    Timer1_Stop();

    LCD_Message("LOCK CLOSED", "PIN: ");
}

// lock is open: * starts a new code, after some seconds it locks again
void Unlocked_Menu(void)
{
    char key;

    state=UNLOCKED;
    Timer1_Start();

    while (state!=LOCKED)
    {
        if (emergency_request)
            return;

        key=Keypad_GetKey();

        if (key==0)
        {
            if (timer_sec>=UNLOCK_TIME)
                Lock_System();
            continue;
        }

        Buzzer_Key();

        if (state==UNLOCKED)
        {
            if (key=='*')
            {
                state=CHANGE_CODE;
                count=0;
                LCD_Message("NEW CODE, THEN #", "");
                Timer1_Start();
            }
        }
        else
        {
            Timer1_Start();

            if (key=='*')
            {
                count=0;
                LCD_Message("NEW CODE, THEN #", "");
            }
            else if (key=='#')
            {
                if (count==4)
                {
                    Code_Save(entered);
                    Code_Load();
                    LCD_Message("CODE SAVED", "");
                    Buzzer_Success();
                    Lock_System();
                }
                else
                    Buzzer_Error();  // needs 4 digits
            }
            else if (count<4)
            {
                entered[count]=key;
                count++;
                LCD_Char(key);  // shown so the user sees typing mistakes
            }
        }
    }
}

// right code: green led, open the lock, happy sound
void Unlock_System(void)
{
    PORTC = 0x08;

#if LOCK_PULSE_MS > 0

    LCD_Message("ACCESS GRANTED", "UNLOCKING");

    Solenoid_Pulse();

    LCD_Message("ACCESS GRANTED", "* = NEW CODE");

#else

    LCD_Message("ACCESS GRANTED", "LOCK DISABLED");

#endif

    Buzzer_Success();

    wrong_count=0;
}

// opens without a code. after this only a reset starts the system again,
// because someone has to check the safe first
void Emergency_Open(void)
{
    emergency_request = 0;

    PORTC = 0x08;

#if LOCK_PULSE_MS > 0

    Solenoid_Pulse();

    LCD_Message("EMERGENCY OPEN", "RESET TO RELOCK");

#else

    LCD_Message("EMERGENCY", "LOCK DISABLED");

#endif

    Buzzer_Emergency();

    // Wait for reset
    while (1)
    {
    }
}

// keypad is ignored here, only the emergency button works
void Lockout_Wait(void)
{
    unsigned char left;
    unsigned char shown=0;

    state=LOCKOUT;
    LCD_Message("KEYPAD LOCKED", "WAIT ");
    Timer1_Start();

    while (timer_sec<LOCKOUT_TIME)
    {
        if (emergency_request)
            return;

        left=LOCKOUT_TIME-timer_sec;
        if (left!=shown)
        {
            shown=left;
            LCD_Cmd(0xC5);
            LCD_Char((char)('0'+left/10));
            LCD_Char((char)('0'+left%10));
        }
        __delay_ms(10);
    }
    wrong_count=0;
}

// 3 wrong codes -> lockout, this makes guessing very slow.
// wrong_count is in ram, so a power cut clears it (we know this limit)
void Wrong_Password(void)
{
    unsigned char i;

    PORTC = 0x02;

    LCD_Message("WRONG PASSWORD", "TRY AGAIN");

    Buzzer_Error();

    wrong_count++;
    if (wrong_count>=MAX_TRIES)
    {
        Lockout_Wait();
        if (emergency_request)
            return;
        Lock_System();
        return;
    }

    for (i = 0; i < 100; i++)
    {
        if (emergency_request)
            return;

        __delay_ms(20);
    }

    Lock_System();
}


// ========================================
// PASSWORD CHECK
// ========================================

// returns 1 only if there are exactly 4 digits and all of them match.
// too_long is needed because 12345 also starts with 1234
unsigned char Check_Password(void)
{
    unsigned char i;

    if (count != 4 || too_long)
        return 0;

    for (i = 0; i < 4; i++)
    {
        if (entered[i] != saved_code[i])
            return 0;
    }

    return 1;
}


// ========================================
// MAIN PROGRAM
// ========================================

// setup runs one time, then while(1) runs forever
void main(void)
{
    char key;

    // Digital inputs
    // PORTA is analog after a reset, 0x06 makes all its pins digital
    ADCON0 = 0x00;
    ADCON1 = 0x06;

    // Keypad rows
    TRISA = 0x3F;

    // Emergency input
    TRISB = 0xFF;

    // Internal PORTB pull-ups
    OPTION_REGbits.nRBPU = 0;

    // Initial output states
    // write 0 before TRISC, so the solenoid can not open at power on
    PORTC = 0x00;

    // RC0 = MOSFET
    // RC1 = Red LED
    // RC2 = Buzzer PWM
    // RC3 = Green LED
    // RC4-RC6 = Keypad columns
    TRISC = 0xF0;

    Buzzer_Stop();

    // LCD outputs
    PORTD = 0x00;
    TRISD = 0x00;

    LCD_Init();
    Code_Load();
    Lock_System();

    // RB0 falling-edge interrupt
    OPTION_REGbits.INTEDG = 0;
  
    INTCONbits.INTF = 0;
    INTCONbits.INTE = 1;

    PIR1bits.TMR1IF=0;
    PIE1bits.TMR1IE=1;
    INTCONbits.PEIE=1;
    INTCONbits.GIE = 1;

    // if the button is already pressed at power on there is no falling edge,
    // so we check it here one time
    if (EMERGENCY == 0)    
        emergency_request = 1;

    while (1)
    {
        if (emergency_request)
            Emergency_Open();

        // 0 means no key
        key = Keypad_GetKey();

        if (emergency_request)
            Emergency_Open();

        // code not finished in time, cancel it
        if (key==0 && state==ENTERING && timer_sec>=ENTRY_TIMEOUT)
        {
            LCD_Message("TIMEOUT", "ENTRY CANCELED");
            Buzzer_Error();
            Lock_System();
        }

        if (key != 0)
        {
            Buzzer_Key();

            if (emergency_request)
                Emergency_Open();

            // * clears the entry, # checks it, everything else is a digit
            if (key == '*')
            {
                Lock_System();
            }

            else if (key == '#')
            {
                if (Check_Password())
                {
                    Unlock_System();
                    Unlocked_Menu();
                }
                else
                    Wrong_Password();
            }

            else if (count < 4)
            {
                entered[count] = key;
                count++;

                // show a star, not the digit, so nobody can read the code
                LCD_Char('*');

                state=ENTERING;
                Timer1_Start();
            }

            else
            {
                too_long=1;
                Timer1_Start();
            }
        }
    }
}
