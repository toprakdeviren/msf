protocol C1 { associatedtype X where X == Int }
protocol C2 { associatedtype X where X == String }
func invalid<T: C1 & C2>(_ t: T) {}
protocol C3 { associatedtype X where X == Int }
func valid<T: C1 & C3>(_ t: T) {}
