// Fill out your copyright notice in the Description page of Project Settings.

using UnrealBuildTool;

public class CropoutSampleProject : ModuleRules
{
	public CropoutSampleProject(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
	
		// Lets our files be included as "Mass/CropoutMassTypes.h", relative to the module folder
		PublicIncludePaths.Add(ModuleDirectory);

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core", "CoreUObject", "Engine", "InputCore", "DeveloperSettings", "GameplayTags", "Niagara", "NavigationSystem",

			// Mass: entities, signals, spawning, movement and representation.
			// A module is needed here for every engine class we derive from or call, otherwise linking fails.
			//   MassEntity, MassCore    the core: entities, fragments, processors, queries
			//   MassSignals             waking up entities (used for the StateTree)
			//   MassCommon              basic fragments such as agent radius and height, names of the processor groups
			//   MassSpawner             entity config assets, traits, spawning
			//   MassActors              the link between an entity and its actor
			//   MassMovement            velocity, forces, movement parameters
			//   MassNavigation          move target, steering, orientation
			//   MassNavMeshNavigation   walking along paths on the NavMesh
			//   MassLOD                 distance to the camera and level of detail
			//   MassRepresentation      showing entities as actors (or meshes)
			// The plugins MassGameplay and MassAI contain most of them and are enabled in the .uproject.
			"MassEntity", "MassCore", "MassSignals", "MassCommon", "MassSpawner", "MassActors",
			"MassMovement", "MassNavigation", "MassNavMeshNavigation", "MassLOD", "MassRepresentation",

			// Villager behaviour: StateTree tasks running on entities. MassAIBehavior connects StateTree with Mass.
			"StateTreeModule", "MassAIBehavior",

			// Animation baked into textures, for far-away villagers
			"AnimToTexture",

			// Unreal Animation Framework: animates the avatars of close villagers, instead of an animation Blueprint
			"UAF",

			// The notify class that spawns Niagara effects: read from the animations of villagers
			"NiagaraAnimNotifies",

			// Path finding of the villagers (CropoutNavigation): the corridor built around a NavMesh path, and the spatial hash
			// grid (THierarchicalHashGrid2D) that finds the nearest tree or crop among thousands
			"NavCorridor", "AIModule",

			// Tunnels of the mutants: meshes made while playing, with the same API as the island generator
			"GeometryCore", "GeometryFramework", "GeometryScriptingCore",

			// Keys for drawing tunnels
			"EnhancedInput",

			// The tunnels remove the stones and plants of the sea bed that lie in them
			"Foliage",

			// The attack view hides the widgets of the player meanwhile
			"UMG"
		});

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });
		
		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}

