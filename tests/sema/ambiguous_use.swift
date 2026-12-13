func f(_ x: Int) -> Int { 1 }
func f(_ x: Int) -> Double { 2 }
let r = f(1)
let s: Int = f(1)
func g(_ x: Int) -> Int { 1 }
func g(_ x: String) -> Double { 2 }
let t = g(1)
func h<T>(_ x: T) -> Int { 1 }
func h<U>(_ x: U) -> Double { 2 }
let u = h(1)
func k(_ x: Optional<Int>) -> Int { 1 }
func k(_ x: Int?) -> Double { 2 }
let v = k(1)
func m<T>(_ x: T) -> Int { 1 }
func m<T: Equatable>(_ x: T) -> Double { 2 }
let w = m(1)
