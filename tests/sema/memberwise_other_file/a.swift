// Two nested types of one name in two outer types; their memberwise initializers are seen
// from another file of the module (b.swift)
public enum NumConfig {
  public struct Sign: Hashable, Sendable {
    var v: Int8
    public static var auto: Sign { Sign(v: 0) }
  }
}
public enum CurConfig {
  public struct Sign: Hashable, Sendable {
    var v: Int8
    var acc: Bool
    public static var auto: Sign { Sign(v: 0, acc: false) }
  }
}
