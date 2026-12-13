// A choice's result not made yet going where nothing is known yet (`b ? u[i] : nil`, the
// conditional's type the `Unicode.Scalar?` of its place later): it waits; made, it converts to
// that place, it is not that place's type (u's element stays Unicode.Scalar).
func f(_ id: String, _ i: Int) -> Unicode.Scalar? {
  var u = Array(id.unicodeScalars)
  let follower: Unicode.Scalar? = i < u.count ? u[i] : nil
  let first: UInt32 = u.isEmpty ? 0 : u[0].value
  u.removeAll()
  return first > 0 ? follower : nil
}
