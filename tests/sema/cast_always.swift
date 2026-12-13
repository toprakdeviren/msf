import Foundation
func f(_ error: Error) -> NSError? { if let ns = error as? NSError { return ns }; return nil }
let o = NSObject()
let h = o as? AnyHashable
let i = 3
let j = i as? Int
let s = "a" as? Int
class A {}
class B: A {}
let b = B()
let a = b as? A
let c = A() as? B
