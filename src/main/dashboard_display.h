/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#pragma once
#include "display.h"
#include <memory>
#include <rapidjson/document.h>

// Own a JSON-built tree of ordinary page/grid_display/native widgets. This is
// only a loader and lifetime holder, not another display or layout algorithm.
class dashboard_display {
  public:
    explicit dashboard_display(const rapidjson::Value &definition);
    ~dashboard_display();
    page &view() const;
    // Reapply JSON sizing hints without replacing widgets or their ranges.
    void refit(const rapidjson::Value &definition);
    // Logical pixel rectangles for comparing the native and browser layouts.
    std::string geometry() const;
    const std::string id;
    const std::string builtin;

  private:
    struct implementation;
    std::unique_ptr<implementation> impl;
};
