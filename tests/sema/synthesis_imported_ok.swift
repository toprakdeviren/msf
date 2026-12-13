// The same structs where the overlay is loaded (`import CoreGraphics`): Equatable, Hashable, Codable
import Foundation
import CoreGraphics
struct A: Equatable { var a: CGPoint }
struct B: Hashable { var a: [CGSize] }
struct C: Codable { var a: CGRect? }
enum E: Equatable { case a(CGVector) }
struct F: Equatable { var (a, b): (CGPoint, Int) }
struct G: Hashable, Codable { var a: CGAffineTransform; var b: Date; var c: URL; var d: NSRange; var e: [UUID] }
