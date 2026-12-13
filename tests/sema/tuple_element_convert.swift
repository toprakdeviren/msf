// Tuple element conversion mismatches report the enclosing tuple's conversion diagnostic,
// including when sibling elements are literals that still need to bind first.
let ok: (Double, Int) = (1, 2)
let p: (Int, Int) = (1, "a")
let q: (Int, (String, Int)) = (1, ("ok", "bad"))
