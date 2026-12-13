switch x {
case .a(let y), .b(let y) where y > 0:
    print(y)
@unknown default:
    break
}
#if os(iOS)
import UIKit
#elseif os(macOS)
import AppKit
#else
let z = 1
#endif
outer: for case let (i, v)? in pairs where i > 0 {
    if v { continue outer }
}
do {
    try f()
} catch let e as MyError where e.code == 1 {
} catch {
}
if case .some(let q) = w, #available(iOS 13, *) { }
repeat { n -= 1 } while n > 0
let x = if a { 1 } else { 2 }
enum E: Int { case a = 1, b; indirect case c(E, label: Int = 0) }
