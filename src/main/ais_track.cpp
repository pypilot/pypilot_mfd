/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "ais_track.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <new>
#ifndef __linux__
#include "esp_heap_caps.h"
#endif

// AIS updates, expiry and WebSocket collection all run on the application
// task. A process-wide revision also distinguishes replacement ship objects.
static uint64_t track_revision;
ais_track::storage *ais_track::allocate()
{
    void *memory=nullptr;
#ifndef __linux__
    memory=heap_caps_malloc(sizeof(storage),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#endif
    if(!memory)memory=malloc(sizeof(storage));
    return memory?new(memory) storage{}:nullptr;
}
ais_track::ais_track(const ais_track &other):revision_(other.revision_)
{
    if(other.count_ && (data_=allocate())) {
        count_=other.count_;
        for(size_t i=0;i<count_;++i)data_->points[i]=other[i];
    }
}
ais_track::ais_track(ais_track &&other) noexcept { swap(other); }
ais_track &ais_track::operator=(ais_track other) noexcept { swap(other);return *this; }
ais_track::~ais_track() { if(data_){data_->~storage();free(data_);} }
void ais_track::swap(ais_track &other) noexcept
{
    std::swap(data_,other.data_);std::swap(first_,other.first_);
    std::swap(count_,other.count_);std::swap(revision_,other.revision_);
}
const ais_track_point &ais_track::operator[](size_t index) const
{
    return data_->points[(first_+index)%capacity];
}
void ais_track::clear()
{
    if(data_){data_->~storage();free(data_);data_=nullptr;}
    if(count_)revision_=++track_revision;
    first_=count_=0;
}
void ais_track::expire(uint64_t now)
{
    if(!count_)return;
    if(now<(*this)[count_-1].time){clear();return;}
    bool changed=false;
    while(count_ && now-(*this)[0].time>window_us) {
        first_=(first_+1)%capacity;--count_;changed=true;
    }
    if(changed)revision_=++track_revision;
    if(!count_){if(data_){data_->~storage();free(data_);data_=nullptr;}first_=0;}
}
void ais_track::record(float lat,float lon,uint64_t now)
{
    expire(now);
    if(!std::isfinite(lat) || !std::isfinite(lon) || std::abs(lat)>90 || std::abs(lon)>180)return;
    if(count_ && now-(*this)[count_-1].time<interval_us)return;
    if(!data_ && !(data_=allocate()))return;
    if(count_==capacity){first_=(first_+1)%capacity;--count_;}
    data_->points[(first_+count_)%capacity]={lat,lon,now};++count_;
    revision_=++track_revision;
}

bool ais_clip_track(float &x0,float &y0,float &x1,float &y1,float radius)
{
    if(!std::isfinite(x0)||!std::isfinite(y0)||!std::isfinite(x1)||!std::isfinite(y1)||!(radius>0))return false;
    const float r2=radius*radius;
    if(x0*x0+y0*y0<=r2 && x1*x1+y1*y1<=r2)return true;
    if(std::min(x0,x1)>radius || std::max(x0,x1)<-radius ||
       std::min(y0,y1)>radius || std::max(y0,y1)<-radius)return false;
    const float dx=x1-x0,dy=y1-y0,a=dx*dx+dy*dy;
    if(a==0)return false;
    const float b=2*(x0*dx+y0*dy),c=x0*x0+y0*y0-r2,disc=b*b-4*a*c;
    if(disc<0)return false;
    const float root=sqrtf(disc),first=std::max(0.f,(-b-root)/(2*a)),last=std::min(1.f,(-b+root)/(2*a));
    if(first>last)return false;
    x1=x0+last*dx;y1=y0+last*dy;x0+=first*dx;y0+=first*dy;
    return true;
}
