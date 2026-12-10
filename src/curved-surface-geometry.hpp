#pragma once
#include <algorithm>
#include <cmath>
namespace curved_display::geometry {
struct Vec2 { double x=0.0, y=0.0; };
inline Vec2 operator+(Vec2 a, Vec2 b){return {a.x+b.x,a.y+b.y};}
inline Vec2 operator-(Vec2 a, Vec2 b){return {a.x-b.x,a.y-b.y};}
inline Vec2 operator*(Vec2 p,double s){return {p.x*s,p.y*s};}
inline Vec2 operator*(double s,Vec2 p){return p*s;}
inline bool finite(Vec2 p){return std::isfinite(p.x)&&std::isfinite(p.y);}
inline double distance(Vec2 a,Vec2 b){return std::hypot(a.x-b.x,a.y-b.y);}
struct CubicBezier {
 Vec2 p0,p1,p2,p3;
 Vec2 evaluate(double t) const {
  t=std::clamp(t,0.0,1.0); const double s=1.0-t;
  return p0*(s*s*s)+p1*(3*s*s*t)+p2*(3*s*t*t)+p3*(t*t*t);
 }
};
struct Surface { CubicBezier top,right,bottom,left; };
inline Surface flat_rectangle(){
 return {
  {{0,0},{1.0/3.0,0},{2.0/3.0,0},{1,0}},
  {{1,0},{1,1.0/3.0},{1,2.0/3.0},{1,1}},
  {{0,1},{1.0/3.0,1},{2.0/3.0,1},{1,1}},
  {{0,0},{0,1.0/3.0},{0,2.0/3.0},{0,1}}
 };
}
inline bool valid(const Surface &s,double eps=1.0e-8){
 const Vec2 p[]={s.top.p0,s.top.p1,s.top.p2,s.top.p3,s.right.p0,s.right.p1,s.right.p2,s.right.p3,
                 s.bottom.p0,s.bottom.p1,s.bottom.p2,s.bottom.p3,s.left.p0,s.left.p1,s.left.p2,s.left.p3};
 for(const Vec2 q:p) if(!finite(q)) return false;
 return distance(s.top.p0,s.left.p0)<=eps && distance(s.top.p3,s.right.p0)<=eps
     && distance(s.bottom.p3,s.right.p3)<=eps && distance(s.bottom.p0,s.left.p3)<=eps;
}
inline bool evaluate(const Surface &s,double u,double v,Vec2 &out){
 if(!valid(s)) return false;
 u=std::clamp(u,0.0,1.0); v=std::clamp(v,0.0,1.0);
 const Vec2 horizontal=s.top.evaluate(u)*(1-v)+s.bottom.evaluate(u)*v;
 const Vec2 vertical=s.left.evaluate(v)*(1-u)+s.right.evaluate(v)*u;
 const Vec2 bilinear=s.top.p0*((1-u)*(1-v))+s.top.p3*(u*(1-v))
                    +s.bottom.p0*((1-u)*v)+s.bottom.p3*(u*v);
 out=horizontal+vertical-bilinear;
 return finite(out);
}
} // namespace curved_display::geometry
