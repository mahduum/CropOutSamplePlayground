#include "Mutants/CropoutSonar.h"
#include "Mutants/CropoutEchoMap.h"
#include "Mutants/CropoutTunnelNetwork.h"

namespace
{
	/** Every mutant starts at another moment: several in one place give more rings, not brighter ones. */
	constexpr double StartOffset = 0.618034;

	constexpr double MinInterval = 0.01;
}

void FCropoutSonar::Advance(const FCropoutTunnelNetwork& Network, const FCropoutTunnelHole& Hole, const TConstArrayView<FCropoutSonarSource> Sources,
	const double Now, const FCropoutSonarSettings& Settings)
{
	const double Interval = FMath::Max<double>(Settings.Interval, MinInterval);
	Bursts.RemoveAll([&](const FBurst& Burst) { return (Now - Burst.Time - Settings.AfterImageLifetime) * Settings.Speed >= Settings.Range; });

	TMap<FMassEntityHandle, double> Times;
	FCropoutEchoMap Map;
	for (int32 Index = 0; Index < Sources.Num(); ++Index)
	{
		const FCropoutSonarSource& Source = Sources[Index];
		const double* Known = NextTimes.Find(Source.Mutant);
		double Next = Known ? *Known : Now + FMath::Frac(Index * StartOffset) * Interval;
		if (Next <= Now)
		{
			// After a long frame one burst is enough.
			const double Time = Now - Next < Interval ? Next : Now;
			Next = Time + Interval;
			Map.Build(Network, Hole, {Source.Location}, Settings.TunnelRadius, Settings.NestRadius, Settings.Range);
			FBurst& Burst = Bursts.AddDefaulted_GetRef();
			Burst.Time = Time;
			Burst.Course.Reserve(Map.Segments.Num());
			for (const FCropoutEchoSegment& Segment : Map.Segments)
			{
				const float FromWay = Segment.FromDistance[0];
				const float ToWay = Segment.ToDistance[0];
				if (FromWay <= ToWay)
				{
					Burst.Course.Add({Segment.From, Segment.To, Segment.FromNormal, Segment.ToNormal, FromWay, ToWay});
				}
				else
				{
					Burst.Course.Add({Segment.To, Segment.From, -Segment.ToNormal, -Segment.FromNormal, ToWay, FromWay});
				}
			}
		}
		Times.Add(Source.Mutant, Next);
	}
	NextTimes = MoveTemp(Times);
}

void FCropoutSonar::AddRings(const FBurst& Burst, const float Way, const float Age, TArray<FCropoutSonarRing>& OutRings)
{
	for (const FPiece& Piece : Burst.Course)
	{
		if (Way >= Piece.FromWay && Way < Piece.ToWay)
		{
			const double Along = (Way - Piece.FromWay) / (Piece.ToWay - Piece.FromWay);
			FCropoutSonarRing& Ring = OutRings.AddDefaulted_GetRef();
			Ring.Center = FMath::Lerp(Piece.From, Piece.To, Along);
			Ring.Forward = FMath::Lerp(Piece.FromNormal, Piece.ToNormal, Along).GetSafeNormal();
			Ring.Way = Way;
			Ring.Age = Age;
		}
	}
}

void FCropoutSonar::GetRings(const double Now, const FCropoutSonarSettings& Settings, const int32 MaxRings, TArray<FCropoutSonarRing>& OutRings) const
{
	OutRings.Reset();
	for (const FBurst& Burst : Bursts)
	{
		const double Age = Now - Burst.Time;
		const float Way = static_cast<float>(Age * Settings.Speed);
		if (Way < Settings.Range)
		{
			AddRings(Burst, Way, FCropoutSonarRing::Leading, OutRings);
		}
		if (Settings.AfterImageInterval <= 0.f || Settings.AfterImageLifetime <= 0.f)
		{
			continue;
		}
		const double Step = FMath::Max<double>(Settings.AfterImageInterval, MinInterval);
		for (int32 Image = FMath::Max(FMath::CeilToInt32((Age - Settings.AfterImageLifetime) / Step), 0); Image * Step < Age; ++Image)
		{
			const float ImageWay = static_cast<float>(Image * Step * Settings.Speed);
			const float ImageAge = static_cast<float>(Age - Image * Step);
			if (ImageWay < Settings.Range && ImageAge < Settings.AfterImageLifetime)
			{
				AddRings(Burst, ImageWay, ImageAge, OutRings);
			}
		}
	}
	if (OutRings.Num() > MaxRings)
	{
		OutRings.Sort([](const FCropoutSonarRing& A, const FCropoutSonarRing& B) { return A.Way < B.Way; });
		OutRings.SetNum(MaxRings);
	}
}

void FCropoutSonar::Reset()
{
	Bursts.Reset();
	NextTimes.Reset();
}
