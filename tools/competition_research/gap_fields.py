"""Shared pure competition gap selector; no acquisition or network dependencies."""
def states(row):
    out=dict(row.get("fields",{}));out.update(row.get("operationalFields",{}));return out
def wanted(row,fields):
    s=states(row)
    return [k for k in fields if s.get(k,"?") in ("I","P","?") and (k!="july1" or s.get(k) in ("I","P"))]
