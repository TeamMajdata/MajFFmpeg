#nullable enable
using UnityEditor;
using UnityEditor.Build;
using UnityEditor.Build.Reporting;
using UnityEngine;
using UnityEngine.Rendering;
using UnityEditor.SceneManagement;
using System;

namespace MajdataPlay.FFmpeg.Validation
{
    /// <summary>Exports a standalone ARM64 MRP test project for iPhone device validation.</summary>
    public static class AppleRecordingBuild
    {
        /// <summary>Creates the isolated scene and exports the iOS Player to the runner's work directory.</summary>
        /// <exception cref="InvalidOperationException">The MRP preset, ProMotion setting or build output is unavailable.</exception>
        public static void Export()
        {
            var scene = EditorSceneManager.NewScene(NewSceneSetup.EmptyScene, NewSceneMode.Single);
            EditorSceneManager.SaveScene(scene, "Assets/Test.unity");
            GraphicsSettings.defaultRenderPipeline = Resources.Load<RenderPipelineAsset>("MRP_Low");
            QualitySettings.renderPipeline = GraphicsSettings.defaultRenderPipeline;
            if (GraphicsSettings.defaultRenderPipeline == null)
            {
                throw new InvalidOperationException("Missing MRP asset.");
            }
            var material = new Material(Shader.Find("Maj/Unlit"));
            material.SetFloat("_Cull", 0);
            AssetDatabase.CreateAsset(material, "Assets/Resources/Pattern.mat");
            PlayerSettings.SetApplicationIdentifier(NamedBuildTarget.iOS, "net.majdata.majffmpeg.recordingtest");
            PlayerSettings.productName = "MajFFmpeg Test";
            PlayerSettings.iOS.targetOSVersionString = "15.0";
            var motion = typeof(PlayerSettings.iOS).GetProperty("appleEnableProMotion", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.Public);
            if (motion == null)
            {
                throw new InvalidOperationException("The selected editor has no ProMotion setting.");
            }
            motion.SetValue(null, true);
            PlayerSettings.colorSpace = ColorSpace.Gamma;
            PlayerSettings.defaultInterfaceOrientation = UIOrientation.Portrait;
            PlayerSettings.SetIl2CppCompilerConfiguration(NamedBuildTarget.iOS, Il2CppCompilerConfiguration.Release);
            var output = Environment.GetEnvironmentVariable("VT_EXPORT") ?? throw new InvalidOperationException("Missing VT_EXPORT.");
            var result = BuildPipeline.BuildPlayer(new[] { "Assets/Test.unity" }, output, BuildTarget.iOS, BuildOptions.None);
            if (result.summary.result != BuildResult.Succeeded)
            {
                throw new InvalidOperationException("iOS export failed");
            }
        }
    }
}
