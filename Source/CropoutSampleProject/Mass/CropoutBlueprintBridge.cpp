#include "Mass/CropoutBlueprintBridge.h"
#include "Engine/World.h"
#include "GameFramework/GameModeBase.h"
#include "HAL/IConsoleManager.h"
#include "Mass/CropoutMassTypes.h"
#include "UObject/EnumProperty.h"
#include "UObject/StructOnScope.h"
#include "UObject/UnrealType.h"

namespace CropoutBlueprintBridge
{
namespace
{
	/**
	 * One call of a Blueprint function, done by hand. The engine's way to call a function that is only known at runtime is
	 * ProcessEvent(function, memory), where the memory is one block that holds all parameters like the members of a
	 * struct. So a call is: find the function, allocate the block, write the inputs, call, read the outputs.
	 * Inputs and outputs are addressed by order, pin names do not matter.
	 */
	struct FCall
	{
		FCall(UObject& InObject, const FName FunctionName)
			: Object(InObject)
			, Function(InObject.FindFunction(FunctionName))
		{
			if (!Function)
			{
				UE_LOG(LogCropoutMass, Verbose, TEXT("%s has no Blueprint function '%s'"), *InObject.GetName(), *FunctionName.ToString());
				return;
			}
			// A UFunction is a UStruct whose members are its parameters. FStructOnScope allocates and initializes such a block and
			// destroys it again at the end of the call.
			Params = MakeUnique<FStructOnScope>(Function);
			for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
			{
				// Reference inputs of Blueprint functions are also flagged as "out", so that flag alone does not mean output.
				const bool bOutput = It->HasAnyPropertyFlags(CPF_OutParm) && !It->HasAnyPropertyFlags(CPF_ReferenceParm);
				(bOutput ? Outputs : Inputs).Add(*It);
			}
		}

		// Nothing checks this call at compile time. If somebody changes the pins of the Blueprint function, this reports it
		// clearly instead of writing to the wrong memory.
		bool Matches(const int32 NumInputs, const int32 NumOutputs) const
		{
			if (!Function)
			{
				return false;
			}
			const bool bMatches = Inputs.Num() == NumInputs && Outputs.Num() == NumOutputs;
			if (!bMatches)
			{
				UE_LOG(LogCropoutMass, Error, TEXT("Blueprint function %s changed: expected %d inputs and %d outputs, found %d and %d"),
					*Function->GetPathName(), NumInputs, NumOutputs, Inputs.Num(), Outputs.Num());
			}
			return bMatches;
		}

		void SetInteger(const int32 Index, const int64 Value)
		{
			if (const FNumericProperty* Numeric = GetNumeric(Inputs[Index]))
			{
				Numeric->SetIntPropertyValue(Inputs[Index]->ContainerPtrToValuePtr<void>(Params->GetStructMemory()), Value);
			}
		}

		int64 GetInteger(const int32 Index) const
		{
			const FNumericProperty* Numeric = GetNumeric(Outputs[Index]);
			return Numeric ? Numeric->GetSignedIntPropertyValue(Outputs[Index]->ContainerPtrToValuePtr<void>(Params->GetStructMemory())) : 0;
		}

		double GetDouble(const int32 Index) const
		{
			const FNumericProperty* Numeric = GetNumeric(Outputs[Index]);
			return Numeric && Numeric->IsFloatingPoint()
				? Numeric->GetFloatingPointPropertyValue(Outputs[Index]->ContainerPtrToValuePtr<void>(Params->GetStructMemory())) : 0.0;
		}

		void SetVector(const int32 Index, const FVector& Value)
		{
			const FStructProperty* Struct = CastField<FStructProperty>(Inputs[Index]);
			if (ensure(Struct && Struct->Struct == TBaseStructure<FVector>::Get()))
			{
				*Struct->ContainerPtrToValuePtr<FVector>(Params->GetStructMemory()) = Value;
			}
		}

		void SetBool(const int32 Index, const bool bValue)
		{
			if (const FBoolProperty* Bool = CastField<FBoolProperty>(Inputs[Index]))
			{
				Bool->SetPropertyValue_InContainer(Params->GetStructMemory(), bValue);
			}
		}

		void Invoke()
		{
			Object.ProcessEvent(Function, Params->GetStructMemory());
		}

	private:
		// Blueprint enums appear as a byte property or as an enum property around a number, depending on the pin. Both end up as
		// a numeric property here, so callers only deal with numbers.
		static const FNumericProperty* GetNumeric(const FProperty* Property)
		{
			const FEnumProperty* Enum = CastField<FEnumProperty>(Property);
			const FNumericProperty* Numeric = Enum ? Enum->GetUnderlyingProperty() : CastField<FNumericProperty>(Property);
			ensureMsgf(Numeric, TEXT("%s is not a number"), *Property->GetPathName());
			return Numeric;
		}

		UObject& Object;
		UFunction* Function;
		TUniquePtr<FStructOnScope> Params;
		TArray<FProperty*, TInlineAllocator<2>> Inputs;
		TArray<FProperty*, TInlineAllocator<2>> Outputs;
	};

	bool SendAmount(UObject& Object, const FName FunctionName, const uint8 Resource, const int32 Quantity)
	{
		FCall Call(Object, FunctionName);
		if (!Call.Matches(2, 0))
		{
			return false;
		}
		Call.SetInteger(0, Resource);
		Call.SetInteger(1, Quantity);
		Call.Invoke();
		return true;
	}
}

bool Interact(AActor& Interactable, double& OutValue)
{
	FCall Call(Interactable, TEXT("Interact"));
	if (!Call.Matches(0, 1))
	{
		return false;
	}
	Call.Invoke();
	OutValue = Call.GetDouble(0);
	return true;
}

void PlayWobble(AActor& Interactable, const FVector& From)
{
	FCall Call(Interactable, TEXT("Play Wobble"));
	if (Call.Matches(1, 0))
	{
		Call.SetVector(0, From);
		Call.Invoke();
	}
}

void EndWobble(AActor& Interactable)
{
	FCall Call(Interactable, TEXT("End Wobble"));
	if (Call.Matches(0, 0))
	{
		Call.Invoke();
	}
}

bool TakeResource(UObject& Source, uint8& OutResource, int32& OutQuantity)
{
	FCall Call(Source, TEXT("Remove Resource"));
	if (!Call.Matches(0, 2))
	{
		return false;
	}
	Call.Invoke();
	OutResource = static_cast<uint8>(Call.GetInteger(0));
	OutQuantity = static_cast<int32>(Call.GetInteger(1));
	return true;
}

bool AddResource(UObject& Target, const uint8 Resource, const int32 Quantity)
{
	return SendAmount(Target, TEXT("Add Resource"), Resource, Quantity);
}

bool ConsumeResource(UObject& Source, const uint8 Resource, const int32 Quantity)
{
	return SendAmount(Source, TEXT("Remove Target Resource"), Resource, Quantity);
}

void SpawnVillagers(UObject& GameMode, const int32 Count)
{
	FCall Call(GameMode, TEXT("Spawn Villagers"));
	if (Call.Matches(1, 0))
	{
		Call.SetInteger(0, Count);
		Call.Invoke();
	}
}

void EndGame(UObject& GameMode, const bool bWin)
{
	FCall Call(GameMode, TEXT("End Game"));
	if (Call.Matches(1, 0))
	{
		Call.SetBool(0, bWin);
		Call.Invoke();
	}
}

void SaveInteractables(UObject& GameInstance)
{
	FCall Call(GameInstance, TEXT("Update All Interactables"));
	if (Call.Matches(0, 0))
	{
		Call.Invoke();
	}
}
}

namespace
{
	FAutoConsoleCommandWithWorldAndArgs AddFoodCommand(TEXT("Cropout.AddFood"), TEXT("Puts food into the stock. Cropout.AddFood [amount], 500 without one."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Arguments, UWorld* World)
		{
			constexpr int32 DefaultAmount = 500;
			const int32 Amount = Arguments.IsEmpty() ? DefaultAmount : FCString::Atoi(*Arguments[0]);
			AGameModeBase* GameMode = World ? World->GetAuthGameMode() : nullptr;
			if (!GameMode || Amount <= 0)
			{
				UE_LOG(LogCropoutMass, Warning, TEXT("No food added: needs a running game and an amount above 0."));
				return;
			}
			if (!CropoutBlueprintBridge::AddResource(*GameMode, FCropoutVillagerParameters().FoodResource, Amount))
			{
				UE_LOG(LogCropoutMass, Warning, TEXT("No food added: the game mode has no stock."));
			}
		}));
}
