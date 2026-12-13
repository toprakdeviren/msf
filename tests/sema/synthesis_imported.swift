// A struct another module declares conforms only as a declaration or an extension says. `import
// Foundation` loads CoreGraphics' C declarations (CGPoint), not its Swift overlay's extensions
// (CGPoint: Equatable): swiftc does not make these structs Equatable
import Foundation
struct A: Equatable { var a: CGPoint }
struct B: Hashable { var a: [CGSize] }
struct C: Codable { var a: CGRect? }
struct D: Equatable { var a: timespec }
enum E: Equatable { case a(CGVector) }
struct F: Equatable { var (a, b): (CGPoint, Int) }
struct G: Equatable { var a: CGFloat; var b: Date; var c: URL; var d: NSRange; var e: [UUID] }
