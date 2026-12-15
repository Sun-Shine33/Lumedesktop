#pragma once

// Outline geometry for the liquid glass material (materials/liquid-glass-studio.h).
//
// C++ port of src/utils/smoothShapeUtils.ts and src/utils/contourUtils.ts from
// https://github.com/iyinchao/liquid-glass-studio (MIT, Copyright (c) 2024
// Charles Yin). The pixel shader evaluates the same smooth-corner cubic and the
// same contour polyline, so both sides must be built from these functions.
//
// All geometry is in CSS px about the shape centre with y up.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace lume_studio_shape {

inline constexpr int kMaxContourPoints = 128;
inline constexpr double kPi = 3.14159265358979323846;

struct Geometry {
  double width = 0, height = 0, radius = 0, smoothing = 1;
};

// Unit-radius cubic: P0=(0,0), P1=(2b,0), P2=(3b,0), P3=(3b+c,d); [b, c, d, extent].
using Transition = std::array<double, 4>;

inline Transition MakeTransition(double angle) {
  if (angle < 0.0001) return {0, 0, 0, 0};
  const double sine = std::sin(angle);
  const double half = std::sin(angle / 2);
  const double d = 2 * half * half;
  const double c = d / std::tan(angle);
  const double b = 3 * d * d / (2 * sine * sine * sine);
  return {b, c, d, 3 * b + c - sine};
}

inline Transition FitTransition(double smoothing, double available) {
  double low = 0;
  double high = std::max(0.0, std::min(1.0, smoothing)) * kPi / 4;
  if (MakeTransition(high)[3] <= available) return MakeTransition(high);
  for (int i = 0; i < 32; ++i) {
    const double mid = (low + high) / 2;
    if (MakeTransition(mid)[3] > available) high = mid; else low = mid;
  }
  return MakeTransition(low);
}

inline double ClampedRadius(const Geometry& g) {
  return std::max(0.0, std::min({g.radius, g.width / 2, g.height / 2}));
}

struct Corners {
  Transition horizontal{}, vertical{};
};

inline Corners BuildSmoothCorners(const Geometry& g) {
  const double radius = ClampedRadius(g);
  return {
    FitTransition(g.smoothing, radius > 0 ? std::max(0.0, g.width / 2 / radius - 1) : 0),
    FitTransition(g.smoothing, radius > 0 ? std::max(0.0, g.height / 2 / radius - 1) : 0),
  };
}

struct Point {
  double x = 0, y = 0;
};

inline Point TransitionPoint(double t, const Transition& k) {
  const double cube = t * t * t;
  return {k[0] * (6 * t - 3 * t * t) + k[1] * cube, k[2] * cube};
}

// The first quadrant of the outline, from the right-hand midpoint to the top midpoint.
inline std::vector<Point> SmoothQuarter(const Geometry& g) {
  const double r = ClampedRadius(g);
  const double w = g.width / 2;
  const double h = g.height / 2;
  if (r == 0) return {{w, 0}, {w, h}, {0, h}};
  const Corners corners = BuildSmoothCorners(g);
  const Transition& top = corners.horizontal;
  const Transition& side = corners.vertical;
  std::vector<Point> points;
  points.reserve(200);
  points.push_back({w, 0});
  points.push_back({w, std::max(0.0, h - r * (1 + side[3]))});
  if (side[2] > 0) {
    for (int i = 1; i <= 64; ++i) {
      const Point p = TransitionPoint(i / 64.0, side);
      points.push_back({w - r * p.y, h - r * (1 + side[3]) + r * p.x});
    }
  }
  const double from = side[2] > 0 ? std::atan2(side[2], side[1]) : 0;
  const double to = kPi / 2 - (top[2] > 0 ? std::atan2(top[2], top[1]) : 0);
  for (int i = 0; i <= 64; ++i) {
    const double angle = from + (to - from) * i / 64;
    points.push_back({w - r + r * std::cos(angle), h - r + r * std::sin(angle)});
  }
  if (top[2] > 0) {
    for (int i = 63; i >= 0; --i) {
      const Point p = TransitionPoint(i / 64.0, top);
      points.push_back({w - r * (1 + top[3]) + r * p.x, h - r * p.y});
    }
  }
  points.push_back({0, h});
  return points;
}

struct Contour {
  // xy, unwrapped perimeter fraction (counter-clockwise from the right-hand
  // midpoint; the shader unwraps the closing segment), 1 / quarter length.
  float points[kMaxContourPoints][4] = {};
  int count = 0;
};

inline Contour BuildRectangleContour(const Geometry& g) {
  struct Sample { double x, y, length; };
  std::vector<Sample> samples;
  samples.push_back({g.width / 2, 0, 0});
  for (const Point& p : SmoothQuarter(g)) {
    const Sample& previous = samples.back();
    const double distance = std::hypot(p.x - previous.x, p.y - previous.y);
    if (distance > 0.000001) samples.push_back({p.x, p.y, previous.length + distance});
  }
  Contour contour;
  const double quarterLength = samples.back().length;
  if (samples.size() < 2 || !(quarterLength > 0)) return contour;

  struct Piece { std::size_t a, b, split; double error; };
  const auto fit = [&samples](std::size_t a, std::size_t b) {
    const Sample& start = samples[a];
    const Sample& end = samples[b];
    Piece piece{a, b, a, 0};
    for (std::size_t i = a + 1; i < b; ++i) {
      const Sample& p = samples[i];
      const double t = (p.length - start.length) / (end.length - start.length);
      const double deviation = std::hypot(p.x - start.x - (end.x - start.x) * t,
                                          p.y - start.y - (end.y - start.y) * t);
      if (deviation > piece.error) { piece.error = deviation; piece.split = i; }
    }
    return piece;
  };
  std::vector<Piece> pieces{fit(0, samples.size() - 1)};
  while (pieces.size() < static_cast<std::size_t>(kMaxContourPoints / 4)) {
    std::size_t worst = pieces.size();
    for (std::size_t i = 0; i < pieces.size(); ++i) {
      if (pieces[i].error > 0.1 && (worst == pieces.size() || pieces[i].error > pieces[worst].error)) worst = i;
    }
    if (worst == pieces.size()) break;
    const Piece p = pieces[worst];
    pieces[worst] = fit(p.a, p.split);
    pieces.insert(pieces.begin() + static_cast<std::ptrdiff_t>(worst) + 1, fit(p.split, p.b));
  }
  std::vector<Sample> quarter;
  quarter.reserve(pieces.size() + 1);
  for (const Piece& p : pieces) quarter.push_back(samples[p.a]);
  quarter.push_back(samples.back());

  const int segmentCount = static_cast<int>(quarter.size()) - 1;
  const auto write = [&contour, quarterLength](double x, double y, double length) {
    float* point = contour.points[contour.count++];
    point[0] = static_cast<float>(x);
    point[1] = static_cast<float>(y);
    point[2] = static_cast<float>(length / (4 * quarterLength));
    point[3] = static_cast<float>(1 / quarterLength);
  };
  for (int i = 0; i < segmentCount; ++i) write(quarter[i].x, quarter[i].y, quarter[i].length);
  for (int i = segmentCount; i > 0; --i) write(-quarter[i].x, quarter[i].y, 2 * quarterLength - quarter[i].length);
  for (int i = 0; i < segmentCount; ++i) write(-quarter[i].x, -quarter[i].y, 2 * quarterLength + quarter[i].length);
  for (int i = segmentCount; i > 0; --i) write(quarter[i].x, -quarter[i].y, 4 * quarterLength - quarter[i].length);
  return contour;
}

// The block the engine appends to the glass constant buffer. Its layout matches
// cornerHorizontal / cornerVertical / contourInfo / contourPoints in the shader.
struct ShaderConstants {
  float cornerHorizontal[4] = {};
  float cornerVertical[4] = {};
  float contourInfo[4] = {};  // contour point count, corner radius in physical px
  float contourPoints[kMaxContourPoints][4] = {};
};

// The radius rule of the classic liquid material, so both draw the same outline:
// an explicit radius (DIP), or 22 DIP scaled with large lenses.
inline float LensRadius(float lensWidth, float lensHeight, float cornerRadiusDip, float dpi) {
  const float zoom = std::max(1.0f, std::min(lensWidth / (340.0f * dpi), lensHeight / (360.0f * dpi)));
  const float radius = cornerRadiusDip > 0 ? cornerRadiusDip * dpi : 22.0f * dpi * zoom;
  return std::max(0.0f, std::min(radius, std::min(lensWidth, lensHeight) * 0.5f));
}

// lensWidth / lensHeight / radius in physical px; dpi is physical px per CSS px.
inline ShaderConstants BuildShaderConstants(float lensWidth, float lensHeight, float radius, float dpi) {
  ShaderConstants constants;
  if (!(dpi > 0) || !(lensWidth > 0) || !(lensHeight > 0)) return constants;
  const Geometry geometry{lensWidth / dpi, lensHeight / dpi, radius / dpi, 1.0};
  const Corners corners = BuildSmoothCorners(geometry);
  for (int i = 0; i < 4; ++i) {
    constants.cornerHorizontal[i] = static_cast<float>(corners.horizontal[i]);
    constants.cornerVertical[i] = static_cast<float>(corners.vertical[i]);
  }
  const Contour contour = BuildRectangleContour(geometry);
  constants.contourInfo[0] = static_cast<float>(contour.count);
  constants.contourInfo[1] = radius;
  std::copy(&contour.points[0][0], &contour.points[0][0] + kMaxContourPoints * 4, &constants.contourPoints[0][0]);
  return constants;
}

}  // namespace lume_studio_shape

// Included here, not at the top: it brings in windows.h, whose min / max macros
// must not reach the code above when a consumer builds without NOMINMAX.
#include "material_api.h"

namespace lume_studio_shape {

inline float Limit(float value, float low, float high) {
  return !(value >= low) ? low : value > high ? high : value;  // NaN becomes low
}

// The settings with every value inside the range of its control.
inline LumeStudioSettings Sanitized(LumeStudioSettings s) {
  s.size = sizeof(LumeStudioSettings);
  s.refThickness = Limit(s.refThickness, 1, 80);
  s.refFactor = Limit(s.refFactor, 1, 4);
  s.refDistance = Limit(s.refDistance, 0, 0.2f);
  s.refDispersion = Limit(s.refDispersion, 0, 50);
  s.tintRed = Limit(s.tintRed, 0, 255);
  s.tintGreen = Limit(s.tintGreen, 0, 255);
  s.tintBlue = Limit(s.tintBlue, 0, 255);
  s.tintAlpha = Limit(s.tintAlpha, 0, 1);
  s.blurRadius = Limit(s.blurRadius, 1, 200);
  s.blurEdge = s.blurEdge ? 1u : 0u;
  s.glareAngle = Limit(s.glareAngle, -180, 180);
  s.glareFactor = Limit(s.glareFactor, 0, 120);
  s.glareRange = Limit(s.glareRange, 0, 100);
  s.glareHardness = Limit(s.glareHardness, 0, 100);
  s.glareConvergence = Limit(s.glareConvergence, 0, 100);
  s.glareOppositeFactor = Limit(s.glareOppositeFactor, 0, 100);
  s.fresnelFactor = Limit(s.fresnelFactor, 0, 100);
  s.fresnelRange = Limit(s.fresnelRange, 0, 100);
  s.fresnelHardness = Limit(s.fresnelHardness, 0, 100);
  s.darkEdgeFactor = Limit(s.darkEdgeFactor, 0, 100);
  s.darkEdgeWidth = Limit(s.darkEdgeWidth, 0, 10);
  s.darkEdgeRange = Limit(s.darkEdgeRange, 0, 100);
  s.darkEdgeFade = Limit(s.darkEdgeFade, 0, 100);
  s.darkEdgeSoftness = Limit(s.darkEdgeSoftness, 0, 5);
  s.darkEdgeLighting = Limit(s.darkEdgeLighting, 0, 100);
  s.shadowFactor = Limit(s.shadowFactor, 0, 100);
  s.shadowExpand = Limit(s.shadowExpand, 2, 100);
  s.shadowX = Limit(s.shadowX, -20, 20);
  s.shadowY = Limit(s.shadowY, -20, 20);
  s.frostTint = Limit(s.frostTint, 0, 100);
  s.frostBlur = Limit(s.frostBlur, 0, 100);
  s.frostBrightness = Limit(s.frostBrightness, 0, 100);
  return s;
}

inline constexpr float kMaxShadowReach = 160.0f;

// How far outside the outline the shadow is drawn, in CSS px: to where the
// reference's exp(-distance / expand) falloff is down to 0.37 % of white, plus
// the shadow offset; 90 at the default settings. The engine sizes the surface
// with it and the shader fades the shadow out over its last third. Zero means
// no shadow.
inline float ShadowReach(const LumeStudioSettings& settings) {
  const LumeStudioSettings s = Sanitized(settings);
  const float peak = 0.6f * s.shadowFactor / 100.0f;
  if (!(peak > 0.00367f)) return 0;
  const float offset = std::fabs(s.shadowX) > std::fabs(s.shadowY) ? std::fabs(s.shadowX) : std::fabs(s.shadowY);
  const float reach = s.shadowExpand * std::log(peak / 0.00367f) + offset;
  return Limit(reach, 0, kMaxShadowReach);
}

// The block after ShaderConstants in the constant buffer; glassControl ..
// shadowControl in the shader.
struct ControlConstants {
  float glass[4] = {};   // refraction thickness (CSS px), factor, distance, dispersion
  float tint[4] = {};    // rgb 0..1, strength
  float blur[4] = {};    // radius (device px), blur the edge too, shadow reach and fade length (CSS px)
  float glare[4] = {};   // angle (rad), factor, range, hardness
  float glare2[4] = {};  // convergence, opposite factor, Fresnel factor, Fresnel range
  float edge[4] = {};    // Fresnel hardness, dark edge factor, width (CSS px), range
  float edge2[4] = {};   // dark edge fade, softness (CSS px), lighting, neutral outer shadow
  float shadow[4] = {};  // factor, expand (CSS px), offset of the shadow shape (CSS px, y up)
};

// Panel units to the reference's uniforms (App.tsx): percentages to fractions,
// degrees to radians, the shadow position negated.
inline ControlConstants BuildControlConstants(const LumeStudioSettings& settings) {
  const LumeStudioSettings s = Sanitized(settings);
  const float reach = ShadowReach(s);
  ControlConstants c;
  c.glass[0] = s.refThickness; c.glass[1] = s.refFactor; c.glass[2] = s.refDistance; c.glass[3] = s.refDispersion;
  c.tint[0] = s.tintRed / 255.0f; c.tint[1] = s.tintGreen / 255.0f; c.tint[2] = s.tintBlue / 255.0f; c.tint[3] = s.tintAlpha;
  c.blur[0] = s.blurRadius; c.blur[1] = s.blurEdge ? 1.0f : 0.0f; c.blur[2] = reach; c.blur[3] = reach / 3.0f;
  c.glare[0] = static_cast<float>(s.glareAngle * kPi / 180.0); c.glare[1] = s.glareFactor / 100.0f;
  c.glare[2] = s.glareRange; c.glare[3] = s.glareHardness / 100.0f;
  c.glare2[0] = s.glareConvergence / 100.0f; c.glare2[1] = s.glareOppositeFactor / 100.0f;
  c.glare2[2] = s.fresnelFactor / 100.0f; c.glare2[3] = s.fresnelRange;
  c.edge[0] = s.fresnelHardness / 100.0f; c.edge[1] = s.darkEdgeFactor / 100.0f;
  c.edge[2] = s.darkEdgeWidth; c.edge[3] = s.darkEdgeRange / 100.0f;
  c.edge2[0] = s.darkEdgeFade / 100.0f; c.edge2[1] = s.darkEdgeSoftness; c.edge2[2] = s.darkEdgeLighting / 100.0f;
  c.shadow[0] = s.shadowFactor / 100.0f; c.shadow[1] = s.shadowExpand; c.shadow[2] = -s.shadowX; c.shadow[3] = -s.shadowY;
  return c;
}

}  // namespace lume_studio_shape
