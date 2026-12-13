// an optional of a type parameter where it is declared: as sure a value as the parameter
func f<T>(_ x: T?) { let y: Int = x; _ = y }
func g<T>(_ x: T?) { let y: T = x; _ = y }
func h<T>(_ x: T) { let y: T? = x; _ = y }
func k<T>(_ x: T?) -> Int? { return x }
struct W<Base: BidirectionalCollection> {
  let base: Base
  func f(_ i: Base.Index) { let x: Int = base[..<i].lastIndex(where: { _ in true }); _ = x }
}
