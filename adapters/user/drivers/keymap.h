#ifndef _ADAPTERS_USER_DRIVERS_KEYMAP_H_
#define _ADAPTERS_USER_DRIVERS_KEYMAP_H_

#include <stdbool.h>
#include <stdint.h>

/* From a key to the character it types, on a US keyboard. A key is known by a number, and
 * two kinds of keyboard use the same numbers for these keys: a PS/2 keyboard's scan codes
 * (set 1, as the PC's controller hands them over) and the key codes of a virtio keyboard,
 * which are Linux's (KEY_A is 30 in both). */
#define KEYMAP_LEFT_SHIFT  42U
#define KEYMAP_RIGHT_SHIFT 54U

/* The character key number `key` types with or without Shift held; 0 if it types none. */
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
    return key < sizeof(plain) ? (shift ? shifted : plain)[key] : 0;
}

#endif /* !_ADAPTERS_USER_DRIVERS_KEYMAP_H_ */
