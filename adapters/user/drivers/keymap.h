#ifndef _ADAPTERS_USER_DRIVERS_KEYMAP_H_
#define _ADAPTERS_USER_DRIVERS_KEYMAP_H_

#include <stdbool.h>
#include <stdint.h>
#include "console_ring.h"

/* From a key to the character it types, on a US keyboard. A key is known by a number, and
 * two kinds of keyboard use the same numbers for these keys: a PS/2 keyboard's scan codes
 * (set 1, as the PC's controller hands them over) and the key codes of a virtio keyboard,
 * which are Linux's (KEY_A is 30 in both). */
#define KEYMAP_LEFT_SHIFT  42U
#define KEYMAP_RIGHT_SHIFT 54U

/* The keys that type no character and are passed on as a key of the console's
 * (enum console_key): F10 to F12, the same number on both keyboards, and Page Up and
 * Page Down, which are not. A virtio keyboard has its own numbers for them. A PS/2
 * keyboard sends the numbers of the keypad's 9 and 3 after a byte that says "not the
 * keypad", and its driver takes that byte for a key coming up and drops it; so the
 * keypad's 9 and 3 are Page Up and Page Down on both, as they are on a PC with Num Lock
 * off. */
#define KEYMAP_F10            68U
#define KEYMAP_F11            87U
#define KEYMAP_F12            88U
#define KEYMAP_KEYPAD_9       73U
#define KEYMAP_KEYPAD_3       81U
#define KEYMAP_PAGE_UP       104U
#define KEYMAP_PAGE_DOWN     109U

/* What key number `key` puts into the console ring with or without Shift held: the
 * character it types, or its enum console_key; 0 if it is neither. */
static inline char keymap_char(uint32_t key, bool shift) {
    static const char plain[] = {
        0,  27, '1','2','3','4','5','6','7','8','9','0','-','=','\b',
        '\t','q','w','e','r','t','y','u','i','o','p','[',']','\n',
        0,  'a','s','d','f','g','h','j','k','l',';','\'','`',
        0,  '\\','z','x','c','v','b','n','m',',','.','/', 0,
        '*', 0,  ' '
    };
    static const char shifted[sizeof(plain)] = {
        0,  27, '!','@','#','$','%','^','&','*','(',')','_','+','\b',
        '\t','Q','W','E','R','T','Y','U','I','O','P','{','}','\n',
        0,  'A','S','D','F','G','H','J','K','L',':','"','~',
        0,  '|','Z','X','C','V','B','N','M','<','>','?', 0,
        '*', 0,  ' '
    };
    if (key < sizeof(plain)) return (shift ? shifted : plain)[key];
    switch (key) {
    case KEYMAP_F10: return (char)CONSOLE_KEY_F10;
    case KEYMAP_F11: return (char)CONSOLE_KEY_F11;
    case KEYMAP_F12: return (char)CONSOLE_KEY_F12;
    case KEYMAP_KEYPAD_9:
    case KEYMAP_PAGE_UP: return (char)CONSOLE_KEY_PAGE_UP;
    case KEYMAP_KEYPAD_3:
    case KEYMAP_PAGE_DOWN: return (char)CONSOLE_KEY_PAGE_DOWN;
    default: return 0;
    }
}

#endif /* !_ADAPTERS_USER_DRIVERS_KEYMAP_H_ */
