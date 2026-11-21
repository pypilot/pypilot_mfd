/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "whitespace_tokenizer.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <locale>
#include <sstream> // Reference implementation, present only in this host test.
#include <type_traits>
#include <vector>

static std::vector<std::string> tokenize(const std::string &input) {
    whitespace_tokenizer reader(input);
    std::vector<std::string> result;
    for(std::string token;reader.next(token);)result.push_back(token);
    std::string token="sentinel";
    assert(!reader.next(token) && token.empty());
    assert(!reader.next(token));
    return result;
}
static void compare(const std::string &input) {
    std::istringstream stream(input);
    stream.imbue(std::locale::classic());
    std::vector<std::string> original;
    for(std::string token;stream>>token;)original.push_back(token);
    assert(original==tokenize(input));
}
int main() {
    static_assert(!std::is_constructible_v<whitespace_tokenizer,std::string&&>,
                  "Do not retain a reference to a temporary string");
    assert(tokenize("").empty());
    assert(tokenize(" \t\r\n\v\f").empty());
    assert((tokenize(" \tget\v wifi_channel\f\r\n")==std::vector<std::string>{"get","wifi_channel"}));
    assert((tokenize("A,AA AB")==std::vector<std::string>{"A,AA","AB"}));
    assert((tokenize("set name \"wind sensor\"")==std::vector<std::string>{"set","name","\"wind","sensor\""}));
    assert((tokenize(std::string("A\0B C",5))==std::vector<std::string>{std::string("A\0B",3),"C"}));
    for(unsigned byte=0;byte<256;++byte)compare(std::string("A")+char(byte)+"B");
    compare(std::string(10000,'x')+"\t"+std::string(10000,'y'));
    uint32_t state=0x41789321;
    const std::string alphabet=" abcdefABCDEF01239,\t\r\n\v\f\"[]{}-_:";
    for(unsigned i=0;i<20000;++i) {
        std::string input;
        for(unsigned j=0;j<i%257;++j) {
            state^=state<<13;state^=state>>17;state^=state<<5;
            input.push_back(i%3?alphabet[state%alphabet.size()]:char(state));
        }
        compare(input);
    }
    puts("PASS: whitespace tokenizer matches C-locale string streams for 20,000 mixed inputs, all byte values, empty input and long tokens");
}
