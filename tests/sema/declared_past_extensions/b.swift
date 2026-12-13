struct W<Base: BidirectionalCollection> {
  let base: Base
  func f(_ i: Base.Index) {
    let x: Int = base[..<i].last!
    _ = x
  }
}
