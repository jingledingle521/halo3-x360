// AES-128 decryption (FIPS-197), for the owner's retail default.xex: the installer reads the game's resource sections
// out of it on the console. The XDK does not declare the kernel's XeCryptAes* functions, so this is self-contained:
// the S-box is computed (multiplicative inverse in GF(2^8), then the affine map) instead of tabulated.
#pragma once
#include <string.h>

class c_aes128_decryptor {
public:
    explicit c_aes128_decryptor(const unsigned char key[16])
    {
        build_tables();
        // key expansion: 44 words
        memcpy(m_round_keys, key, 16);
        unsigned char rcon = 1;
        for (int i = 4; i < 44; ++i) {
            unsigned char t[4];
            memcpy(t, m_round_keys + 4 * (i - 1), 4);
            if (i % 4 == 0) {
                unsigned char first = t[0];
                t[0] = (unsigned char)(s_sbox[t[1]] ^ rcon);
                t[1] = s_sbox[t[2]];
                t[2] = s_sbox[t[3]];
                t[3] = s_sbox[first];
                rcon = xtime(rcon);
            }
            for (int k = 0; k < 4; ++k)
                m_round_keys[4 * i + k] = (unsigned char)(m_round_keys[4 * (i - 4) + k] ^ t[k]);
        }
    }

    void decrypt_block(const unsigned char in[16], unsigned char out[16]) const
    {
        unsigned char s[16];
        memcpy(s, in, 16);
        add_round_key(s, 10);
        for (int round = 9; round >= 1; --round) {
            inv_shift_rows(s);
            for (int i = 0; i < 16; ++i)
                s[i] = s_inv_sbox[s[i]];
            add_round_key(s, round);
            inv_mix_columns(s);
        }
        inv_shift_rows(s);
        for (int i = 0; i < 16; ++i)
            s[i] = s_inv_sbox[s[i]];
        add_round_key(s, 0);
        memcpy(out, s, 16);
    }

    // CBC: `iv` is updated to the last ciphertext block, so a stream can be decrypted in pieces.
    void decrypt_cbc(const unsigned char *in, unsigned char *out, unsigned length, unsigned char iv[16]) const
    {
        unsigned char block[16], next_iv[16];
        for (unsigned offset = 0; offset + 16 <= length; offset += 16) {
            memcpy(next_iv, in + offset, 16);
            decrypt_block(in + offset, block);
            for (int i = 0; i < 16; ++i)
                out[offset + i] = (unsigned char)(block[i] ^ iv[i]);
            memcpy(iv, next_iv, 16);
        }
    }

private:
    unsigned char m_round_keys[176];
    static unsigned char s_sbox[256], s_inv_sbox[256];
    static bool s_tables_built;

    static unsigned char xtime(unsigned char x) { return (unsigned char)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
    static unsigned char multiply(unsigned char a, unsigned char b)
    {
        unsigned char result = 0;
        while (b) {
            if (b & 1)
                result ^= a;
            a = xtime(a);
            b >>= 1;
        }
        return result;
    }
    static void build_tables()
    {
        if (s_tables_built)
            return;
        for (int i = 0; i < 256; ++i) {
            unsigned char inverse = 0;
            if (i) {
                for (int j = 1; j < 256; ++j) {
                    if (multiply((unsigned char)i, (unsigned char)j) == 1) {
                        inverse = (unsigned char)j;
                        break;
                    }
                }
            }
            unsigned char x = inverse, value = 0x63;
            for (int k = 0; k < 5; ++k) {   // b ^ rot1(b) ^ rot2(b) ^ rot3(b) ^ rot4(b) ^ 0x63
                value ^= x;
                x = (unsigned char)((x << 1) | (x >> 7));
            }
            s_sbox[i] = value;
            s_inv_sbox[value] = (unsigned char)i;
        }
        s_tables_built = true;
    }
    void add_round_key(unsigned char s[16], int round) const
    {
        for (int i = 0; i < 16; ++i)
            s[i] ^= m_round_keys[16 * round + i];
    }
    // The state is column-major: byte r + 4c is row r, column c.
    static void inv_shift_rows(unsigned char s[16])
    {
        unsigned char t[16];
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                t[r + 4 * ((c + r) % 4)] = s[r + 4 * c];
        memcpy(s, t, 16);
    }
    static void inv_mix_columns(unsigned char s[16])
    {
        for (int c = 0; c < 4; ++c) {
            unsigned char *col = s + 4 * c;
            unsigned char a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
            col[0] = (unsigned char)(multiply(a0, 14) ^ multiply(a1, 11) ^ multiply(a2, 13) ^ multiply(a3, 9));
            col[1] = (unsigned char)(multiply(a0, 9) ^ multiply(a1, 14) ^ multiply(a2, 11) ^ multiply(a3, 13));
            col[2] = (unsigned char)(multiply(a0, 13) ^ multiply(a1, 9) ^ multiply(a2, 14) ^ multiply(a3, 11));
            col[3] = (unsigned char)(multiply(a0, 11) ^ multiply(a1, 13) ^ multiply(a2, 9) ^ multiply(a3, 14));
        }
    }
};

__declspec(selectany) unsigned char c_aes128_decryptor::s_sbox[256];
__declspec(selectany) unsigned char c_aes128_decryptor::s_inv_sbox[256];
__declspec(selectany) bool c_aes128_decryptor::s_tables_built;
