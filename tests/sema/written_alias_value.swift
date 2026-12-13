// A value of an alias of a written type with arguments (`typealias V4 = SIMD4<Float>`): of that
// type, its members and arguments known (`q[1]` a Float); a tuple's (`Void`) kept by its name.
typealias V4 = SIMD4<Float>
func sum(_ q: V4) -> Float {
  let w = q[3], x = q[0], y = q[1], z = q[2]
  let t = (-w * y).addingProduct(x, z)
  return t + (z * w).addingProduct(x, y)
}
