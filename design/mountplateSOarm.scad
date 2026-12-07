$fn=40;
difference(){
translate([-200,-100,-5])import("plate.stl",convexity=3);

translate([30,30,23])rotate([90,0,0])cylinder(d=4.5,h=50);
translate([0,30,23])rotate([90,0,0])cylinder(d=4.5,h=50);
}