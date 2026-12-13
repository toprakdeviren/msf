// Swift Evolution proposals (5.9–6.2) that changed the syntax: one sample each; swiftc 6.4
// -parse accepts all of them.

// SE-0366 consume
func h(_ a: [Int]) { let b = a; let c = consume b; _ = copy c }
// SE-0380 if_switch_expr
func f(_ b: Bool, _ n: Int) -> String {
  let s = if b { "a" } else { "b" }
  let t = switch n { case 0: "zero" default: "other" }
  return s + t
}
// SE-0382 macro_decl
@freestanding(expression) macro stringify<T>(_ value: T) -> (T, String) = #externalMacro(module: "M", type: "S")
@attached(member, names: named(init)) macro Init() = #externalMacro(module: "M", type: "I")
let p = #stringify(1 + 2)
// SE-0390 noncopyable
struct File: ~Copyable {
  consuming func close() {}
  deinit {}
}
func take(_ f: consuming File) {}
func look(_ f: borrowing File) {}

// SE-0393 packs
func all<each T>(_ value: repeat each T) -> (repeat each T) { (repeat each value) }
struct Box<each T> { var items: (repeat each T) }
// SE-0408 pack_iteration
func g<each T>(_ v: repeat each T) { for x in repeat each v { print(x) } }
// SE-0409 import_access
private import Foundation
// SE-0412 nonisolated_unsafe
nonisolated(unsafe) var counter = 0
// SE-0413 typed_throws
enum E: Error { case x }
func t() throws(E) -> Int { throw .x }
let cl = { () throws(E) -> Int in 1 }
// SE-0427 noncopyable_generics
struct W<T: ~Copyable>: ~Copyable { var t: T }
extension W: Copyable where T: Copyable {}
// SE-0430 sending
func s(_ x: sending Int) -> sending Int { x }
// SE-0431 isolated_any
func run(_ f: @isolated(any) () async -> Void) {}
// SE-0439 trailing_commas
func tc<T,>(_ a: Int, _ b: Int,) -> (Int, Int,) { (a, b,) }
let tcl = tc(1, 2,)
// SE-0446 nonescapable
struct Span2: ~Escapable { }
// SE-0449 nonisolated_type
nonisolated struct NS {}
// SE-0451 raw_identifiers
func `with space`() {}
let `1x` = 1
// SE-0452 value_generics
struct V<let N: Int> { }
let v: V<4>
// SE-0458 unsafe_expr
func u(_ p: UnsafePointer<Int>) -> Int { unsafe p.pointee }
// SE-0461 nonsending
nonisolated(nonsending) func ns() async {}
@concurrent func cc() async {}
// SE-0470 isolated_conformance
protocol P { func p() }
@MainActor struct IC: @MainActor P { func p() {} }
// SE-0476 abi
@abi(func oldName()) func newName() {}
// SE-0479 method_keypaths
struct K { func f() -> Int { 1 } }
let kp = \K.f()
// SE-0481 weak_let
class C {}
func wl(_ c: C) { weak let w = c; _ = w }
// SE-0483 inline_array_sugar
let a: [3 of Int] = [1, 2, 3]
let m: [2 of [2 of Double]]