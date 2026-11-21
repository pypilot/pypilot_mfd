/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include <cstddef>
#include <string>

// The command/settings formats use the six ASCII whitespace characters.
// Avoid pulling in iostream/locale machinery just to split words. Punctuation,
// quotes, NUL and high bytes remain ordinary token bytes, as with the C locale.
// The source must outlive this reader and stay unchanged while it is read.
class whitespace_tokenizer {
public:
    explicit whitespace_tokenizer(const std::string &source) : input(source) {}
    whitespace_tokenizer(std::string &&) = delete;

    bool next(std::string &token) {
        const auto first=input.find_first_not_of(" \t\r\n\v\f",position);
        if(first==std::string::npos) {
            position=input.size();
            token.clear();
            return false;
        }
        const auto end=input.find_first_of(" \t\r\n\v\f",first);
        token.assign(input,first,end==std::string::npos?end:end-first);
        position=end==std::string::npos?input.size():end;
        return true;
    }

private:
    const std::string &input;
    std::size_t position=0;
};
