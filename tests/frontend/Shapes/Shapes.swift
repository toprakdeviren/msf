// The module App imports: a type, an operator of its own, a function.
infix operator <> : AdditionPrecedence

public struct Size {
  public var width: Int
  public var height: Int
  public init(width: Int, height: Int) {
    self.width = width
    self.height = height
  }
}

public func <> (a: Size, b: Size) -> Size {
  Size(width: a.width + b.width, height: a.height + b.height)
}

public func area(_ size: Size) -> Int { size.width * size.height }
