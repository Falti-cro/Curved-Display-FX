#include "curved-surface-geometry.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
using namespace curved_display::geometry;
static bool near(double a,double b,double e=1.0e-8){return std::abs(a-b)<=e;}
static void flat_rectangle_test(){
 const auto s=flat_rectangle(); assert(valid(s)); Vec2 p;
 assert(evaluate(s,0.25,0.75,p)); assert(near(p.x,0.25)); assert(near(p.y,0.75));
}
static void exact_boundary_test(){
 auto s=flat_rectangle();
 s.top.p1.y=-0.18; s.top.p2.y=-0.12; s.bottom.p1.y=1.15; s.bottom.p2.y=1.22;
 s.left.p1.x=-0.08; s.left.p2.x=-0.04; s.right.p1.x=1.08; s.right.p2.x=1.13;
 assert(valid(s));
 for(int i=0;i<=100;++i){
  const double t=i/100.0; Vec2 p;
  assert(evaluate(s,t,0,p)&&distance(p,s.top.evaluate(t))<1e-8);
  assert(evaluate(s,t,1,p)&&distance(p,s.bottom.evaluate(t))<1e-8);
  assert(evaluate(s,0,t,p)&&distance(p,s.left.evaluate(t))<1e-8);
  assert(evaluate(s,1,t,p)&&distance(p,s.right.evaluate(t))<1e-8);
 }
}
static void asymmetric_surface_test(){
 auto s=flat_rectangle(); s.top.p1.y=0.12; s.top.p2.y=0.02;
 s.bottom.p1.y=0.82; s.bottom.p2.y=1.18; s.right.p1.x=1.22; s.right.p2.x=1.10;
 assert(valid(s)); Vec2 p; assert(evaluate(s,0.5,0.5,p)); assert(finite(p)); assert(p.x>0.5);
}
static void invalid_join_test(){
 auto s=flat_rectangle(); s.right.p0.x+=0.1; assert(!valid(s)); Vec2 p; assert(!evaluate(s,0.5,0.5,p));
}
static void contour_triangulation_test(){
 std::vector<Vec2> convex{{0,0},{1,0},{1,1},{0,1}};std::vector<unsigned> idx;assert(triangulate(convex,idx));assert(idx.size()==6);
 std::vector<Vec2> concave{{0,0},{1,0},{1,1},{0.5,0.4},{0,1}};assert(triangulate(concave,idx));assert(idx.size()==9);
 std::vector<Vec2> invalid{{0,0},{1,1},{0,1},{1,0}};assert(!triangulate(invalid,idx));
}

static void contour_to_coons_surface_test(){
 std::vector<Vec2> contour;
 // Clockwise rounded-rectangle-like boundary with bowed top and bottom.
 for(int i=0;i<=20;++i){double u=i/20.0;contour.push_back({u,0.12+0.08*std::sin(u*3.141592653589793)});}
 for(int i=1;i<=12;++i){double v=i/12.0;contour.push_back({1.0,0.2+0.6*v});}
 for(int i=1;i<=20;++i){double u=1.0-i/20.0;contour.push_back({u,0.8-0.06*std::sin(u*3.141592653589793)});}
 for(int i=1;i<12;++i){double v=1.0-i/12.0;contour.push_back({0.0,0.2+0.6*v});}
 Surface fitted; assert(surface_from_contour(contour,fitted)); assert(valid(fitted));
 Vec2 p; assert(evaluate(fitted,0.5,0,p)); assert(p.y>0.15);
 assert(evaluate(fitted,0.5,1,p)); assert(p.y<0.85);
}

static void non_finite_handle_test(){
 auto s=flat_rectangle(); s.top.p1.x=std::numeric_limits<double>::quiet_NaN(); assert(!valid(s));
}
int main(){
 flat_rectangle_test(); exact_boundary_test(); asymmetric_surface_test(); invalid_join_test(); contour_triangulation_test(); contour_to_coons_surface_test(); non_finite_handle_test();
 std::cout << "Curved surface geometry tests passed.\n"; return 0;
}
