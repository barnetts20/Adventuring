// Adventuring - headless rules core.

#include "SimAttributes.h"
#include "SimFormulas.h"

FSimAttributes::FSimAttributes()
{
	for (int32 Index = 0; Index < Num; ++Index)
	{
		Scores[Index] = 10;
	}
}

int32 FSimAttributes::Modifier(ESimAttribute Attribute) const
{
	return SimFormulas::AttributeModifier(Get(Attribute));
}

int32 FSimAttributes::PointBuyTotal() const
{
	int32 Total = 0;
	for (int32 Index = 0; Index < Num; ++Index)
	{
		const int32 Cost = SimFormulas::PointBuyCost(Scores[Index]);
		if (Cost < 0)
		{
			return -1;
		}
		Total += Cost;
	}
	return Total;
}

bool FSimAttributes::operator==(const FSimAttributes& Other) const
{
	for (int32 Index = 0; Index < Num; ++Index)
	{
		if (Scores[Index] != Other.Scores[Index])
		{
			return false;
		}
	}
	return true;
}
