/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <cstdio>
#include <string>
#include "rapidjson/document.h"
#include "rapidjson/writer.h"
#include "rapidjson/stringbuffer.h"

// Small JSON serialization example.
int main()
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);

    float lpwind_dir=343.3, wind_knots=121.2;

    writer.StartObject(); {
        writer.String("wind");
        writer.StartObject(); {
            writer.String("direction");
            writer.Double(lpwind_dir);
            writer.String("knots");
            writer.Double(wind_knots);
        }
        writer.EndObject();
    }
    writer.EndObject();

    std::string s = buffer.GetString();

    printf("hi %s\n", s.c_str());
}
