// Adventuring - headless rules core.

#include "SimGeo.h"

#include "SimUnit.h"

namespace SimGeo
{
	double RadiusForSize(ESimSize Size)
	{
		switch (Size)
		{
		case ESimSize::Small: return 0.35;
		case ESimSize::Large: return 0.6;
		case ESimSize::Medium:
		default:              return 0.4;
		}
	}

	double Distance(const FSimPos& A, const FSimPos& B)
	{
		return (B - A).Size();
	}

	double Gap(const FSimPos& A, double RadiusA, const FSimPos& B, double RadiusB)
	{
		return FMath::Max(0.0, Distance(A, B) - RadiusA - RadiusB);
	}

	double Gap(const FSimUnit& A, const FSimUnit& B)
	{
		return Gap(A.Position, A.Radius, B.Position, B.Radius);
	}

	double GapFrom(const FSimUnit& A, const FSimPos& At, const FSimUnit& B)
	{
		return Gap(At, A.Radius, B.Position, B.Radius);
	}

	double GapToPoint(const FSimUnit& Unit, const FSimPos& Point)
	{
		return FMath::Max(0.0, Distance(Unit.Position, Point) - Unit.Radius);
	}

	bool Adjacent(const FSimUnit& A, const FSimUnit& B)
	{
		return Within(Gap(A, B), MeleeReach);
	}

	bool Overlaps(const FSimPos& A, double RadiusA, const FSimPos& B, double RadiusB)
	{
		return Distance(A, B) < RadiusA + RadiusB - Epsilon;
	}

	FSimPos Direction(const FSimPos& From, const FSimPos& To)
	{
		return (To - From).Normal();
	}

	FSimPos FromAngle(double Degrees)
	{
		const double Radians = Degrees * 3.14159265358979323846 / 180.0;
		return FSimPos(FMath::Cos(Radians), FMath::Sin(Radians));
	}

	double AngleOf(const FSimPos& Vector)
	{
		double Degrees = FMath::Atan2(Vector.Y, Vector.X) * 180.0 / 3.14159265358979323846;
		if (Degrees < 0.0)
		{
			Degrees += 360.0;
		}
		return Degrees;
	}

	int32 SampleCount(const FSimPos& A, const FSimPos& B, double Step)
	{
		return FMath::Max(1, FMath::CeilToInt(Distance(A, B) / Step - Epsilon));
	}

	FSimPos Lerp(const FSimPos& A, const FSimPos& B, double Alpha)
	{
		return FSimPos(A.X + (B.X - A.X) * Alpha, A.Y + (B.Y - A.Y) * Alpha);
	}

	double DistanceToSegment(const FSimPos& Point, const FSimPos& A, const FSimPos& B)
	{
		const FSimPos Segment = B - A;
		const double LengthSquared = Segment.SizeSquared();
		if (LengthSquared < Epsilon)
		{
			return Distance(Point, A);
		}
		const double Alpha = FMath::Clamp((Point - A).Dot(Segment) / LengthSquared, 0.0, 1.0);
		return Distance(Point, Lerp(A, B, Alpha));
	}

	bool SegmentsIntersect(const FSimPos& A, const FSimPos& B, const FSimPos& C, const FSimPos& D, double& OutAlpha)
	{
		const FSimPos R = B - A;
		const FSimPos S = D - C;
		const double Denominator = R.Cross(S);
		const FSimPos AC = C - A;
		if (FMath::Abs(Denominator) < Epsilon)
		{
			// Parallel: they meet only if collinear and overlapping.
			if (FMath::Abs(AC.Cross(R)) > Epsilon)
			{
				return false;
			}
			const double LengthSquared = R.SizeSquared();
			if (LengthSquared < Epsilon)
			{
				OutAlpha = 0.0;
				return DistanceToSegment(A, C, D) < Epsilon;
			}
			const double T0 = AC.Dot(R) / LengthSquared;
			const double T1 = (D - A).Dot(R) / LengthSquared;
			const double Low = FMath::Max(0.0, FMath::Min(T0, T1));
			const double High = FMath::Min(1.0, FMath::Max(T0, T1));
			OutAlpha = Low;
			return Low <= High;
		}
		const double T = AC.Cross(S) / Denominator;
		const double U = AC.Cross(R) / Denominator;
		if (T < -Epsilon || T > 1.0 + Epsilon || U < -Epsilon || U > 1.0 + Epsilon)
		{
			return false;
		}
		OutAlpha = FMath::Clamp(T, 0.0, 1.0);
		return true;
	}

	double SegmentDistance(const FSimPos& A, const FSimPos& B, const FSimPos& C, const FSimPos& D)
	{
		double Alpha = 0.0;
		if (SegmentsIntersect(A, B, C, D, Alpha))
		{
			return 0.0;
		}
		return FMath::Min(FMath::Min(DistanceToSegment(A, C, D), DistanceToSegment(B, C, D)),
			FMath::Min(DistanceToSegment(C, A, B), DistanceToSegment(D, A, B)));
	}

	bool PointInPolygon(const FSimPos& Point, const TArray<FSimPos>& Polygon)
	{
		bool bInside = false;
		const int32 Count = Polygon.Num();
		for (int32 Index = 0, Previous = Count - 1; Index < Count; Previous = Index++)
		{
			const FSimPos& P = Polygon[Index];
			const FSimPos& Q = Polygon[Previous];
			if ((P.Y > Point.Y) != (Q.Y > Point.Y))
			{
				const double CrossX = P.X + (Point.Y - P.Y) * (Q.X - P.X) / (Q.Y - P.Y);
				if (Point.X < CrossX)
				{
					bInside = !bInside;
				}
			}
		}
		return bInside;
	}

	double PathLength(const FSimPos& Start, const TArray<FSimPos>& Path)
	{
		double Total = 0.0;
		FSimPos Previous = Start;
		for (const FSimPos& Point : Path)
		{
			Total += Distance(Previous, Point);
			Previous = Point;
		}
		return Total;
	}

	FString Metres(double Value)
	{
		const double Rounded = FMath::RoundToDouble(Value * 10.0) / 10.0;
		if (FMath::IsNearlyEqual(Rounded, FMath::RoundToDouble(Rounded), 1.0e-6))
		{
			return FString::Printf(TEXT("%d m"), FMath::RoundToInt(Rounded));
		}
		return FString::Printf(TEXT("%.1f m"), Rounded);
	}
}
