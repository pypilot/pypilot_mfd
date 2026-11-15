/* Copyright (C) 2024 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

$fn = 60;

len = 10;
module head() {
  rotate(90, [1, 0, 0])
      difference() {
         scale([1, .5, 1]) {
         cylinder(h=len, r1=5.6, r2=5);
          translate([0,0,len])
          sphere(5);
          }
         translate([0, 0, -1])
            cylinder(h=len, r=2.1);
      }
}

rotate([-90,0,0])
    head();
