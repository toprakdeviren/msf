let value: Any = 1
let forced = value as! Int as Any
let optional = value as? Int as Any
let typeTest = value is Int as Any
let erased = value as Any is Int
