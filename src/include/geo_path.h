#ifndef FREEJ_GEO_PATH_H
#define FREEJ_GEO_PATH_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

class GeoPath {
 public:
  struct Point {
    double x;
    double y;
  };

  struct Segment {
    Point from;
    Point to;
    double end_distance;
    bool starts_contour = false;
    bool closes_contour = false;
  };

  struct Sample {
    std::size_t segment;
    Point point;
  };

  static constexpr double min_coordinate = std::numeric_limits<std::int16_t>::min();
  static constexpr double max_coordinate = std::numeric_limits<std::int16_t>::max();
  static constexpr std::size_t max_segments = 65536;

  /// Build a measured contour from interleaved floats without retaining the buffer.
  template<class T>
  static std::optional<GeoPath> polyline(const T *xy, std::size_t count) {
    if (!xy || count < 4 || count % 2 || count / 2 > max_segments + 1)
      return std::nullopt;
    GeoPath path;
    path.segments_.reserve(count / 2 - 1);
    for (std::size_t i = 0; i < count; i += 2) {
      const Point point{xy[i], xy[i + 1]};
      if (!(point.x >= min_coordinate && point.x <= max_coordinate &&
            point.y >= min_coordinate && point.y <= max_coordinate))
        return std::nullopt;
      if (i == 0) path.move_to(point);
      else if (!path.line_to(point)) return std::nullopt;
    }
    return path;
  }

  void move_to(Point point);
  bool line_to(Point point);
  bool cubic_to(Point control1, Point control2, Point end);
  bool close();
  bool has_anchor() const { return current_.has_value(); }
  double length() const { return segments_.empty() ? 0.0 : segments_.back().end_distance; }

  const std::vector<Segment> &segments() const { return segments_; }
  // Both queries take normalized progress. sample() requires a nonempty segment list.
  Sample sample(double progress) const;
  std::optional<Point> point_at(double progress) const;
  std::optional<Point> tangent_at(double progress) const;
  std::optional<GeoPath> trim(double start, double end, double phase) const;
  bool prefix_fits(Sample tip, Point offset) const;

 private:
  // Keep the measured geometry as commands extend it. A move changes the
  // pen and anchor without inserting a segment between contours.
  std::vector<Segment> segments_;
  std::optional<Point> current_;
  Point anchor_{};
  bool starts_contour_ = true;
};

#endif
