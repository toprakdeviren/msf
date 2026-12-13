// `T: AnyObject` is met by what a type is (a class), not by a conformance it declares: of two
// overloads (`inout T`, `inout T?`), the one that takes the class is chosen
final class Box { var x = 0 }
func ku<T>(_ object: inout T) -> Bool where T : AnyObject { true }
func ku<T>(_ object: inout T?) -> Bool where T : AnyObject { true }
func f(_ b: inout Box) -> Bool { ku(&b) }
func k1<T>(_ object: inout T) -> Bool where T : AnyObject { true }
func f1(_ b: inout Box) -> Bool { k1(&b) }
func k2<T>(_ object: inout T?) -> Bool where T : AnyObject { true }
func f2(_ b: inout Box?) -> Bool { k2(&b) }
func f3(_ b: inout Box?) -> Bool { ku(&b) }
