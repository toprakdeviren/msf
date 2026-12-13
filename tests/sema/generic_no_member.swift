protocol P { var p: Int { get } }
class K { var k = 1 }
func f<T>(_ x: T) { _ = x.nosuch; _ = T.nosuch }
func g<T: P>(_ x: T) { _ = x.p; _ = x.nosuch; _ = T.nosuch }
func h<T: K>(_ x: T) { _ = x.k; _ = x.nosuch }
func i<T>(_ x: T) where T: Collection { _ = x.count; _ = x.nosuch; _ = x.first }
func j<T: Collection>(_ x: T) where T.Element: P { _ = x.first?.p; _ = x.indices }
extension Collection { func k() { _ = self.count; _ = Self.Element.self } }
