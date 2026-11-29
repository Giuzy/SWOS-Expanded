"""Reference arithmetic only: not a substitute for executing CalculateViewResult."""
import unittest
def bench_average(records):
    weights = [(value, 1 if gk else 4) for value, gk, eligible in records if eligible]
    total = sum(w for _, w in weights)
    return (sum(v*w for v,w in weights) + total//2)//total if total else 0
def offset(raw):
    raw=max(-12,min(12,raw))
    return int(raw*3/4)
class TestQuick(unittest.TestCase):
    def test_sizes(self):
        for n in range(16):
            self.assertEqual(bench_average([(20,False,True)]*n),20 if n else 0)
    def test_unavailable(self):
        self.assertEqual(bench_average([(20,False,True)]*3+[(0,False,False)]*2),20)
        self.assertEqual(bench_average([(40,True,True),(20,False,True)]),24)
        self.assertEqual(bench_average([(0,False,False)]*15),0)
    def test_offset(self):
        for x in range(-24,25):
            self.assertEqual(offset(x),-offset(-x))
            self.assertLessEqual(abs(offset(x)),9)
if __name__=='__main__': unittest.main()
