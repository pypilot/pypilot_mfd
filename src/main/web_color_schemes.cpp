/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "web_color_schemes.h"
#include "color_scheme.h"
#include "web_app.h"

std::string web_color_schemes_receive(const std::string &message)
{
    std::string error;
    if(!color_schemes_update(message,error))return web_error_json(error);
    return color_schemes_json();
}

#ifndef __linux__
static esp_err_t schemes_get(httpd_req_t *req)
{
    const auto data=color_schemes_json();
    httpd_resp_set_type(req,"application/json");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    return httpd_resp_send(req,data.data(),data.size());
}
void web_color_schemes_register(httpd_handle_t server)
{
    httpd_uri_t uri={};uri.uri="/api/color_schemes";uri.method=HTTP_GET;uri.handler=schemes_get;
    ESP_ERROR_CHECK(httpd_register_uri_handler(server,&uri));
}
#endif
