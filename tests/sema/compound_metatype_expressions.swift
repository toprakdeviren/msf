struct Outer<T> {
  struct Inner<U> { init() {} }
}
protocol P {}
enum MyEnum { case a, b }

func verifyCompoundMetatypes() {
  let a: String = [Range<Int>]()
  let b: String = [String.Index]()
  let c: String = [Swift.Range<Int>]()
  let d: String = [Outer<Int>.Inner<String>]()
  let e: String = [any P]()
  let f: String = [(Int) -> String]()
  let g: String = (UInt64, UInt64).self
  let h: String = (x: Int, y: Range<Int>).self
  let i: String = Swift.Range<Int>.self
  let j: String = Swift.Range<Int>(0..<1)
  let k: String = UInt8?.self
  let l: [MyEnum] = [MyEnum.a]
  _ = l
}
