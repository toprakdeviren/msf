// A tuple where another tuple as long is: element by element (`Int` where `Int?` is),
// the place's labels taken by an unlabeled one; labels that differ do not.
func f(_ a: Int, _ b: Int) -> (lo: Int?, hi: Int?) { return (a, b) }
func g(_ s: String, _ b: Bool) { var t: (String?, Bool) = ("", false); t = (s, b); _ = t }
func h(_ s: String) -> (String, [(String, String)]?) { let x: [(String, String)] = []; return (s, x) }
func k(_ a: Int) -> (x: Int, y: Int) { let t = (a, a); return t }
func bad(_ a: Int) -> (x: Int, y: Int) { let t = (p: a, q: a); return t }
func bad2(_ a: Int) -> (Int, String) { return (a, a) }
