// An initializer of a default parameter and one of no default, both taking one argument
public struct Sub { }
public struct AS {
  public init(_ string: String, attributes: Int = 0) {}
  public init(_ substring: Sub) {}
  public init() {}
}
