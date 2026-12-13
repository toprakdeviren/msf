// A qualified type in a member's signature (`String.Index`), read before the universe: kept as
// written, not its last name (`Index`, the type around's nested AS.Index); `Swift.Int` still Int.
public struct AS {
  public struct Index { var o = 0 }
  var _text: String = ""
  func _soff(_ i: String.Index) -> Int { 0 }
  func next(_ i: String.Index) -> Int { _soff(_text.index(after: i)) }
}
func g(_ x: Swift.Int) -> Int { x }
