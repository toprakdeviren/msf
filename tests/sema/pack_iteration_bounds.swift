protocol Described { func describe() -> String }
struct PackBox<Element>: Described { func describe() -> String { "" } }

func inspect<each Item>(_ values: repeat each Item) where repeat each Item: Described {
  for item in repeat each values { _ = item.describe() }
}

func inspectBoxes<each Item>(_ values: repeat each Item) where repeat PackBox<each Item>: Described {
  for item in repeat each values { _ = item.describe() }
}
