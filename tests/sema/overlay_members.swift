// `import Foundation` loads CoreGraphics' C declarations (CGPoint), not its Swift overlay: the
// overlay's members (`zero`, `applying`, `Equatable`) are not there to find or to meet a requirement.
import Foundation
func equatable<T: Equatable>(_: T) {}
func use(_ point: CGPoint, _ transform: CGAffineTransform, _ spec: timespec) {
  _ = CGPoint.zero
  _ = point.applying(transform)
  _ = point.debugDescription
  equatable(CGPoint())
  equatable(timespec())
  _ = point.x
  _ = CGPoint(x: 1, y: 2)
}
