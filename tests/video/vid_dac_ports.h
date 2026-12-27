/* What the palette ports read back on a VGA, checked the same way on every card. The DACs have one address register
   (IMS G171 and what followed it): 3C7h and 3C8h both set it, and it moves on
     - after the blue byte is written, and
     - as soon as a read index is written, and again after each blue byte read: a read is always one entry ahead.
   So 3C8h gives the index after a write index, and the index plus one after a read index, also halfway through a colour.
   3C7h does not give the address: the VGA answers with its DAC state, 0 after a write index and 3 after a read one. The
   BIOSes' save state call (INT 10h, AX=1C01h) goes by both: with bit 0 of 3C7h set it keeps 3C8h less one. */
#ifndef VID_DAC_PORTS_H
#define VID_DAC_PORTS_H

#define DAC_PORTS_GREEN   1 /* NeoMagic: 3C8h already gives the entry after next once green has been read */
#define DAC_PORTS_ADDRESS 2 /* 3C7h gives the address, as the RAMDAC does: the card has no DAC state */

#define DAC_PORTS_TEST(OUT, IN, CHECK, flags)                                                                             \
    do {                                                                                                                  \
        static const uint8_t first_[] = { 0x00, 0x54, 0x55, 0xfe, 0xff };                                                 \
        for (unsigned n_ = 0; n_ < sizeof(first_); n_++) {                                                                \
            const int i_ = first_[n_];                                                                                    \
            uint8_t   was_[6];                                                                                            \
            int       a_;                                                                                                 \
            int       want_;                                                                                              \
                                                                                                                          \
            OUT(0x3c7, i_);                                                                                               \
            for (int k_ = 0; k_ < 6; k_++)                                                                                \
                was_[k_] = IN(0x3c9);                                                                                     \
            /* Two entries written, then read, and the ports looked at before each byte and after the last. */            \
            OUT(0x3c8, i_);                                                                                               \
            for (int k_ = 0; k_ <= 6; k_++) {                                                                             \
                want_ = (i_ + (k_ / 3)) & 0xff;                                                                           \
                a_    = IN(0x3c8);                                                                                        \
                CHECK(a_ == want_, "write index %02x, %d bytes on: 3C8h is %02x, not %02x", i_, k_, a_, want_);           \
                want_ = ((flags) & DAC_PORTS_ADDRESS) ? want_ : 0;                                                        \
                a_    = IN(0x3c7);                                                                                        \
                CHECK(a_ == want_, "write index %02x, %d bytes on: 3C7h is %02x, not %02x", i_, k_, a_, want_);           \
                if (k_ < 6)                                                                                               \
                    OUT(0x3c9, 0x11 + k_);                                                                                \
            }                                                                                                             \
            OUT(0x3c7, i_);                                                                                               \
            for (int k_ = 0; k_ <= 6; k_++) {                                                                             \
                want_ = (i_ + 1 + (k_ / 3) + ((((flags) & DAC_PORTS_GREEN) && ((k_ % 3) == 2)) ? 1 : 0)) & 0xff;          \
                a_    = IN(0x3c8);                                                                                        \
                CHECK(a_ == want_, "read index %02x, %d bytes on: 3C8h is %02x, not %02x", i_, k_, a_, want_);            \
                want_ = ((flags) & DAC_PORTS_ADDRESS) ? want_ : 3;                                                        \
                a_    = IN(0x3c7);                                                                                        \
                CHECK(a_ == want_, "read index %02x, %d bytes on: 3C7h is %02x, not %02x", i_, k_, a_, want_);            \
                if (k_ < 6) {                                                                                             \
                    a_ = IN(0x3c9);                                                                                       \
                    CHECK(a_ == (0x11 + k_), "read index %02x: byte %d is %02x, not %02x", i_, k_, a_, 0x11 + k_);        \
                }                                                                                                         \
            }                                                                                                             \
            OUT(0x3c8, i_);                                                                                               \
            for (int k_ = 0; k_ < 6; k_++)                                                                                \
                OUT(0x3c9, was_[k_]);                                                                                     \
        }                                                                                                                 \
        OUT(0x3c8, 0);                                                                                                    \
    } while (0)

#endif /*VID_DAC_PORTS_H*/
