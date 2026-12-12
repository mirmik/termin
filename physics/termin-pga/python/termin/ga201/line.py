from termin.ga201.point import Point2


class Line2:
    def __init__(self, x, y, z):
        n = (x*x + y*y)**0.5
        self.x = x / n
        self.y = y / n
        self.z = z / n
        
    def __str__(self):
        return str((self.x, self.y, self.z))

    def __repr__(self):
        return str(self)

    def bulk_norm(self):
        return (self.x*self.x + self.y*self.y)**0.5

    def parameter_point(self, t):
        n = self.bulk_norm()
        # Start at the perpendicular foot from the origin, then follow the tangent.
        scale = -self.z / (n * n)
        return Point2(
            self.x * scale - self.y * (t / n),
            self.y * scale + self.x * (t / n),
        )

    def unitized(self):
        x, y = self.x, self.y
        n = (x*x + y*y)**0.5
        return Line2(self.x/n, self.y/n, self.z/n)
