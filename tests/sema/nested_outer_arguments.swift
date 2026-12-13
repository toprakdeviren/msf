// A nested type of a generic one keeps its outer type's arguments (`Dictionary<String,
// Int>.Keys`, `EnumeratedSequence<[String]>.Iterator.Element`): `keys.sorted()` an [String],
// enumerated()'s elements (Int, String). Without them `id` was not known and `T.idToRow[id]`
// took the Index subscript (`rows[ri]` an ArraySlice: "has no member 'bcp'").
struct Row { var cells: [Int] = []; var bcp = "" }
final class Tab { var rows: [Row] = []; var idToRow: [String: Int] = [:] }
func names(_ T: Tab, _ pieces: [String]) -> String {
  var out = ""
  for id in T.idToRow.keys.sorted() {
    guard let ri = T.idToRow[id] else { continue }
    out += T.rows[ri].bcp + id
  }
  for (i, piece) in pieces.enumerated() where i > 0 {
    out += piece.filter { !$0.isNumber }.lowercased()
  }
  return out
}
