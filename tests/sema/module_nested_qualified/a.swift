public struct AS {
  public struct Index: Comparable { var u: Int; public static func < (a: Index, b: Index) -> Bool { a.u < b.u } }
  var _text = ""
  func _soff(_ i: String.Index) -> Int { _text.utf8.distance(from: _text.utf8.startIndex, to: i) }
}
