// `true`/`false`: a literal of the type its place expects (`ExpressibleByBooleanLiteral`), Bool
// by default.
import Foundation
var isDir: ObjCBool = false
func f() { isDir = true }
let b = true
let n: Int = b
let bad: Int = false
