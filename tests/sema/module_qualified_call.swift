// A module's name, then one of its outermost declarations (`Swift.min`, `names … modules`):
// looked up in that module, called or not, a trailing closure's parameter known from it.
func move(_ to: UnsafeMutableRawPointer?, _ from: UnsafeRawPointer?, _ count: Int) {}
struct Inline { var bytes: (UInt8, UInt8, UInt8, UInt8) = (0, 0, 0, 0) }
func shift(_ inline: inout Inline, _ at: Int) {
  Swift.withUnsafeMutableBytes(of: &inline.bytes) { raw in
    let base = raw.baseAddress!
    move(base + at, base + 1, 2)
  }
}
let low: Int = Swift.min(3, 4)
let size: Int = Swift.abs(-3)
// Of a module it exports (`Darwin.atoi`: `_DarwinFoundation3`'s, which Darwin re-exports): looked
// up in it too, its result typed.
import Foundation
let wave = Darwin.cos(0.5) * 2
let parsed: Int32 = Darwin.atoi("3")
let wrong: String = Darwin.atoi("3")
