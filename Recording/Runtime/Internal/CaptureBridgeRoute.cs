#nullable enable
using System;
using UnityEngine;
using UnityEngine.Rendering;

namespace MajdataPlay.FFmpeg.Internal
{
    /// <summary>Tracks the single capture bridge that holds a capturer's action, so that it is removed from the bridge that added it.</summary>
    /// <remarks>
    /// Use on the Unity main thread. The route only compares references and never uses Unity's overloaded null comparison; the caller
    /// decides whether a camera is still alive before it asks for a new bridge.
    /// </remarks>
    internal sealed class CaptureBridgeRoute
    {
        /// <summary>Gets the bridge that currently holds the action, or null when no bridge holds it.</summary>
        public IFFmpegCaptureBridge? Current { get; private set; }
        /// <summary>Retains the callback to remove even if the next recording uses a different transport.</summary>
        private Action<RenderTexture, CommandBuffer>? _textureAction;

        /// <summary>Moves the action to a bridge, removing it from the bridge that holds it first; does nothing when that bridge is the target.</summary>
        /// <param name="camera">
        /// The camera the action belongs to, possibly destroyed. A null reference or a null action skips the removal, as no
        /// bridge can hold them.
        /// </param>
        /// <param name="action">The capture action.</param>
        /// <param name="textureAction">Optional direct texture action for bridges that expose a resolved color.</param>
        /// <param name="target">
        /// The bridge that must hold the action, or null to hold it nowhere. The caller passes null when the camera is
        /// destroyed or the action is null, because neither can be added.
        /// </param>
        /// <remarks>
        /// When removal throws, <see cref="Current"/> keeps the bridge that still holds the action. When adding throws,
        /// <see cref="Current"/> is null, because the action was removed from its previous bridge.
        /// </remarks>
        public void MoveTo(Camera? camera, Action<RenderTargetIdentifier, CommandBuffer>? action, IFFmpegCaptureBridge? target,
            Action<RenderTexture, CommandBuffer>? textureAction = null)
        {
            if (target is not IFFmpegTextureCaptureBridge)
            {
                textureAction = null;
            }

            if (ReferenceEquals(Current, target) && ReferenceEquals(_textureAction, textureAction))
            {
                return;
            }

            var current = Current;
            if (current != null && camera is not null && action != null)
            {
                if (_textureAction != null && current is IFFmpegTextureCaptureBridge textureBridge)
                {
                    textureBridge.RemoveTextureCaptureAction(camera, _textureAction);
                }
                else
                {
                    current.RemoveCaptureAction(camera, action);
                }
            }

            Current = null;
            _textureAction = null;
            if (target == null || camera is null || action == null)
            {
                return;
            }

            if (textureAction != null && target is IFFmpegTextureCaptureBridge direct)
            {
                direct.AddTextureCaptureAction(camera, textureAction);
                _textureAction = textureAction;
            }
            else
            {
                target.AddCaptureAction(camera, action);
            }
            Current = target;
        }
    }
}
