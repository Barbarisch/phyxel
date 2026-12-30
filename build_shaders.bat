@echo off
REM Build shaders script for Windows
REM Requires Vulkan SDK to be installed

REM ---------------------------------------------------------------------------------------
REM ERROR HANDLING IS LOAD-BEARING. Compiles use `%GLSLANG% ... || ( ... exit /b 1 )`.
REM
REM Do NOT rewrite these as a following `if %errorlevel% neq 0`. Inside ANY parenthesised
REM block (an if/else, a for body) cmd expands %VAR% when it PARSES the block,
REM not when it executes each line -- so every such check read ONE stale value captured before
REM any shader compiled. A shader could fail, print its compiler errors, and the script would
REM sail past the check and print "All shaders compiled successfully!" with exit code 0,
REM leaving a STALE committed .spv on disk while CI stayed green. That is the pink-world
REM failure mode (20341333) with the extra twist that the source did not even compile.
REM
REM `setlocal enabledelayedexpansion` + !errorlevel! is NOT the fix: with setlocal active,
REM `exit /b` triggers an implicit endlocal that restores the PREVIOUS errorlevel, so the
REM script halts correctly and still returns 0. `||` tests the command's real exit status as
REM it runs, needs no expansion, and leaves exit /b free to propagate.
REM
REM Set SHADERS_NONINTERACTIVE=1 to skip the `pause` on failure (CI, tests, agents).
REM ---------------------------------------------------------------------------------------

echo Building shaders...

REM Try to find glslangValidator in common locations
set GLSLANG=""
if exist "%VULKAN_SDK%\Bin\glslangValidator.exe" (
    set GLSLANG="%VULKAN_SDK%\Bin\glslangValidator.exe"
) else if exist "%VULKAN_SDK%\bin\glslangValidator.exe" (
    set GLSLANG="%VULKAN_SDK%\bin\glslangValidator.exe"
) else (
    REM Try to find it in PATH. `where ... && set` (not a following `if %errorlevel%`, which
    REM this else-block would expand at parse time and so always see the stale value).
    where glslangValidator.exe >nul 2>nul && set GLSLANG=glslangValidator.exe
)

REM ONE compiler: glslangValidator (ships with every Vulkan SDK). The glslc-only branch was
REM deleted 2026-10-04 (DebrisInteractionPlan 1a): it could never complete a build, because
REM the rules after it always used glslangValidator's -V.
if %GLSLANG%=="" (
    echo ERROR: Could not find glslangValidator
    echo Please ensure Vulkan SDK is installed and VULKAN_SDK environment variable is set
    echo Current VULKAN_SDK: %VULKAN_SDK%
    if not defined SHADERS_NONINTERACTIVE pause
    exit /b 1
)

echo Using shader compiler: %GLSLANG%

echo Compiling static voxel vertex shader...
%GLSLANG% -V -I. shaders\static_voxel.vert -o shaders\static_voxel.vert.spv || goto :shader_error

echo Compiling dynamic voxel vertex shader...
%GLSLANG% -V -I. shaders\dynamic_voxel.vert -o shaders\dynamic_voxel.vert.spv || goto :shader_error

echo Compiling character vertex shader...
%GLSLANG% -V -I. shaders\character.vert -o shaders\character.vert.spv || goto :shader_error

echo Compiling instanced character vertex shader...
%GLSLANG% -V -I. shaders\character_instanced.vert -o shaders\character_instanced.vert.spv || goto :shader_error

echo Compiling character fragment shader...
%GLSLANG% -V -I. shaders\character.frag -o shaders\character.frag.spv || goto :shader_error

echo Compiling voxel fragment shader...
%GLSLANG% -V -I. shaders\voxel.frag -o shaders\voxel.frag.spv || goto :shader_error

echo Compiling voxel depth prepass fragment shader...
%GLSLANG% -V -I. shaders\voxel_depth.frag -o shaders\voxel_depth.frag.spv || goto :shader_error

echo Compiling sky shaders ^(atmosphere^)...
%GLSLANG% -V -I. shaders\sky.vert -o shaders\sky.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\sky.frag -o shaders\sky.frag.spv || goto :shader_error

echo Compiling shadow vertex shader...
%GLSLANG% -V -I. shaders\shadow.vert -o shaders\shadow.vert.spv || goto :shader_error

echo Compiling shadow fragment shader...
%GLSLANG% -V -I. shaders\shadow.frag -o shaders\shadow.frag.spv || goto :shader_error

echo Compiling debug voxel vertex shader...
%GLSLANG% -V -I. shaders\debug_voxel.vert -o shaders\debug_voxel.vert.spv || goto :shader_error

echo Compiling debug voxel fragment shader...
%GLSLANG% -V -I. shaders\debug_voxel.frag -o shaders\debug_voxel.frag.spv || goto :shader_error

echo Compiling sky shaders ^(atmosphere^)...
%GLSLANG% -V -I. shaders\sky.vert -o shaders\sky.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\sky.frag -o shaders\sky.frag.spv || goto :shader_error

echo Compiling debug line vertex shader...
%GLSLANG% -V -I. shaders\debug_line.vert -o shaders\debug_line.vert.spv || goto :shader_error

echo Compiling debug line fragment shader...
%GLSLANG% -V -I. shaders\debug_line.frag -o shaders\debug_line.frag.spv || goto :shader_error

echo Compiling post-process vertex shader...
%GLSLANG% -V -I. shaders\post_process.vert -o shaders\post_process.vert.spv || goto :shader_error

echo Compiling post-process fragment shader...
%GLSLANG% -V -I. shaders\post_process.frag -o shaders\post_process.frag.spv || goto :shader_error

echo Compiling temporal resolve fragment shader...
%GLSLANG% -V -I. shaders\taa.frag -o shaders\taa.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\mover_velocity.vert -o shaders\mover_velocity.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\mover_velocity.frag -o shaders\mover_velocity.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\contact_ao.frag -o shaders\contact_ao.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\reflection_trace.frag -o shaders\reflection_trace.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\weather_cover.frag -o shaders\weather_cover.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\weather_rain.frag -o shaders\weather_rain.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\fog_shafts.frag -o shaders\fog_shafts.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\fog_composite.frag -o shaders\fog_composite.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\cloud_march.frag -o shaders\cloud_march.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\cloud_composite.frag -o shaders\cloud_composite.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\blit.frag -o shaders\blit.frag.spv || goto :shader_error

echo Compiling bloom fragment shader...
%GLSLANG% -V -I. shaders\bloom.frag -o shaders\bloom.frag.spv || goto :shader_error
echo Compiling GI probe field compute shader...
%GLSLANG% -V -Ishaders shaders\gi_probe.comp -o shaders\gi_probe.comp.spv || goto :shader_error

echo Compiling particle expand compute shader...
%GLSLANG% -V -Ishaders shaders\particle_expand.comp -o shaders\particle_expand.comp.spv || goto :shader_error

echo Compiling particle grid clear compute shader...
%GLSLANG% -V -Ishaders shaders\particle_grid_clear.comp -o shaders\particle_grid_clear.comp.spv || goto :shader_error

echo Compiling particle grid build compute shader...
%GLSLANG% -V -Ishaders shaders\particle_grid_build.comp -o shaders\particle_grid_build.comp.spv || goto :shader_error

echo Compiling particle sort scatter compute shader...
%GLSLANG% -V -Ishaders shaders\particle_sort_scatter.comp -o shaders\particle_sort_scatter.comp.spv || goto :shader_error

echo Compiling particle scan block compute shader...
%GLSLANG% -V -Ishaders shaders\particle_scan_block.comp -o shaders\particle_scan_block.comp.spv || goto :shader_error

echo Compiling particle scan blocksums compute shader...
%GLSLANG% -V -Ishaders shaders\particle_scan_blocksums.comp -o shaders\particle_scan_blocksums.comp.spv || goto :shader_error

echo Compiling particle scan add compute shader...
%GLSLANG% -V -Ishaders shaders\particle_scan_add.comp -o shaders\particle_scan_add.comp.spv || goto :shader_error

echo Compiling solver_sync_in compute shader...
%GLSLANG% -V -Ishaders shaders\solver_sync_in.comp -o shaders\solver_sync_in.comp.spv || goto :shader_error
echo Compiling solver_kinematic_sync compute shader...
%GLSLANG% -V -Ishaders shaders\solver_kinematic_sync.comp -o shaders\solver_kinematic_sync.comp.spv || goto :shader_error

echo Compiling solver_integrate compute shader...
%GLSLANG% -V -Ishaders shaders\solver_integrate.comp -o shaders\solver_integrate.comp.spv || goto :shader_error

echo Compiling solver_narrowphase compute shader...
%GLSLANG% -V -Ishaders shaders\solver_narrowphase.comp -o shaders\solver_narrowphase.comp.spv || goto :shader_error

echo Compiling solver_voxel compute shader...
%GLSLANG% -V -Ishaders shaders\solver_voxel.comp -o shaders\solver_voxel.comp.spv || goto :shader_error

echo Compiling solver_sync_out compute shader...
%GLSLANG% -V -Ishaders shaders\solver_sync_out.comp -o shaders\solver_sync_out.comp.spv || goto :shader_error

echo Compiling solver_csr_clear compute shader...
%GLSLANG% -V -Ishaders shaders\solver_csr_clear.comp -o shaders\solver_csr_clear.comp.spv || goto :shader_error

echo Compiling solver_csr_count compute shader...
%GLSLANG% -V -Ishaders shaders\solver_csr_count.comp -o shaders\solver_csr_count.comp.spv || goto :shader_error

echo Compiling solver_prefix_sum compute shader...
%GLSLANG% -V -Ishaders shaders\solver_prefix_sum.comp -o shaders\solver_prefix_sum.comp.spv || goto :shader_error

echo Compiling solver_csr_scatter compute shader...
%GLSLANG% -V -Ishaders shaders\solver_csr_scatter.comp -o shaders\solver_csr_scatter.comp.spv || goto :shader_error

echo Compiling solver_body_color compute shader...
%GLSLANG% -V -Ishaders shaders\solver_body_color.comp -o shaders\solver_body_color.comp.spv || goto :shader_error

echo Compiling solver_dual compute shader...
%GLSLANG% -V -Ishaders shaders\solver_dual.comp -o shaders\solver_dual.comp.spv || goto :shader_error

echo Compiling solver_primal compute shader...
%GLSLANG% -V -Ishaders shaders\solver_primal.comp -o shaders\solver_primal.comp.spv || goto :shader_error

echo Compiling solver_warmstart_save compute shader...
%GLSLANG% -V -Ishaders shaders\solver_warmstart_save.comp -o shaders\solver_warmstart_save.comp.spv || goto :shader_error

echo Compiling solver_hardcontact compute shader...
%GLSLANG% -V -Ishaders shaders\solver_hardcontact.comp -o shaders\solver_hardcontact.comp.spv || goto :shader_error

echo Compiling kinematic voxel vertex shader...
%GLSLANG% -V -I. shaders\kinematic_voxel.vert -o shaders\kinematic_voxel.vert.spv || goto :shader_error

echo Compiling UI vertex shader...
%GLSLANG% -V -I. shaders\ui.vert -o shaders\ui.vert.spv || goto :shader_error

echo Compiling UI fragment shader...
%GLSLANG% -V -I. shaders\ui.frag -o shaders\ui.frag.spv || goto :shader_error

echo Compiling character shadow vertex shader...
%GLSLANG% -V -I. shaders\character_shadow.vert -o shaders\character_shadow.vert.spv || goto :shader_error

echo Compiling kinematic shadow vertex shader...
%GLSLANG% -V -I. shaders\kinematic_shadow.vert -o shaders\kinematic_shadow.vert.spv || goto :shader_error

echo Compiling dynamic shadow vertex shader...
%GLSLANG% -V -I. shaders\dynamic_shadow.vert -o shaders\dynamic_shadow.vert.spv || goto :shader_error

echo Compiling SSAO fragment shader...
%GLSLANG% -V -I. shaders\ssao.frag -o shaders\ssao.frag.spv || goto :shader_error

echo Compiling SSAO blur fragment shader...
%GLSLANG% -V -I. shaders\ssao_blur.frag -o shaders\ssao_blur.frag.spv || goto :shader_error

echo Compiling transparent voxel fragment shader...
%GLSLANG% -V -I. shaders\transparent_voxel.frag -o shaders\transparent_voxel.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\decal_multiply.frag -o shaders\decal_multiply.frag.spv || goto :shader_error

    echo Compiling sky shaders ^(atmosphere^)...
    %GLSLANG% -V -I. shaders\sky.vert -o shaders\sky.vert.spv || goto :shader_error
    %GLSLANG% -V -I. shaders\sky.frag -o shaders\sky.frag.spv || goto :shader_error

echo Compiling mirror voxel fragment shader...
%GLSLANG% -V -I. shaders\mirror_voxel.frag -o shaders\mirror_voxel.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\mirror_voxel_vf.frag -o shaders\mirror_voxel_vf.frag.spv || goto :shader_error

    echo Compiling sky shaders ^(atmosphere^)...
    %GLSLANG% -V -I. shaders\sky.vert -o shaders\sky.vert.spv || goto :shader_error
    %GLSLANG% -V -I. shaders\sky.frag -o shaders\sky.frag.spv || goto :shader_error

echo Compiling VFX particle vertex shader...
%GLSLANG% -V -I. shaders\vfx.vert -o shaders\vfx.vert.spv || goto :shader_error

echo Compiling VFX particle fragment shader...
%GLSLANG% -V -I. shaders\vfx.frag -o shaders\vfx.frag.spv || goto :shader_error

echo Compiling underwater overlay fragment shader...
%GLSLANG% -V -I. shaders\water_underwater.frag -o shaders\water_underwater.frag.spv || goto :shader_error

:: WaterCore Phase C kernels (docs/WaterCore.md 15.11); they include shaders/water_core.glsl
echo Compiling WaterCore GPU kernel wc_fill_advect...
%GLSLANG% -V -Ishaders shaders\wc_fill_advect.comp -o shaders\wc_fill_advect.comp.spv || goto :shader_error

echo Compiling WaterCore GPU kernel wc_vel_advect...
%GLSLANG% -V -Ishaders shaders\wc_vel_advect.comp -o shaders\wc_vel_advect.comp.spv || goto :shader_error

echo Compiling WaterCore GPU kernel wc_face_ops...
%GLSLANG% -V -Ishaders shaders\wc_face_ops.comp -o shaders\wc_face_ops.comp.spv || goto :shader_error

echo Compiling WaterCore GPU kernel wc_column_ops...
%GLSLANG% -V -Ishaders shaders\wc_column_ops.comp -o shaders\wc_column_ops.comp.spv || goto :shader_error

echo Compiling WaterCore GPU kernel wc_classify...
%GLSLANG% -V -Ishaders shaders\wc_classify.comp -o shaders\wc_classify.comp.spv || goto :shader_error

echo Compiling WaterCore GPU kernel wc_rbgs...
%GLSLANG% -V -Ishaders shaders\wc_rbgs.comp -o shaders\wc_rbgs.comp.spv || goto :shader_error

echo Compiling WaterCore GPU kernel wc_extrap...
%GLSLANG% -V -Ishaders shaders\wc_extrap.comp -o shaders\wc_extrap.comp.spv || goto :shader_error

echo Compiling WaterCore GPU kernel wc_bricks...
%GLSLANG% -V -Ishaders shaders\wc_bricks.comp -o shaders\wc_bricks.comp.spv || goto :shader_error

echo Compiling WaterCore GPU kernel wc_reduce...
%GLSLANG% -V -Ishaders shaders\wc_reduce.comp -o shaders\wc_reduce.comp.spv || goto :shader_error

echo Compiling WaterCore GPU kernel wc_sources...
%GLSLANG% -V -Ishaders shaders\wc_sources.comp -o shaders\wc_sources.comp.spv || goto :shader_error
echo Compiling WaterCore GPU kernel wc_boundary - 54.2 W5.2 prescribed-surface columns...
%GLSLANG% -V -Ishaders shaders\wc_boundary.comp -o shaders\wc_boundary.comp.spv || goto :shader_error
echo Compiling WaterCore GPU kernel wc_momentum - 26.26 the debris exchange on the device...
%GLSLANG% -V -Ishaders shaders\wc_momentum.comp -o shaders\wc_momentum.comp.spv || goto :shader_error

echo Compiling WaterCore GPU kernel wc_ripple - 25.34 the ripple layer step...
%GLSLANG% -V -Ishaders shaders\wc_ripple.comp -o shaders\wc_ripple.comp.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\wc_ripple_limit.comp -o shaders\wc_ripple_limit.comp.spv || goto :shader_error
echo Compiling WaterCore GPU kernel wc_rbgs_line - 28 zebra line sweeps...
%GLSLANG% -V -Ishaders shaders\wc_rbgs_line.comp -o shaders\wc_rbgs_line.comp.spv || goto :shader_error
echo Compiling WaterCore GPU kernel wc_mg - 50.7 MGPCG pressure solve...
%GLSLANG% -V -Ishaders shaders\wc_mg.comp -o shaders\wc_mg.comp.spv || goto :shader_error
echo Compiling WaterCore GPU kernel wc_tall - 27.22 tall cells collapse / expand...
%GLSLANG% -V -Ishaders shaders\wc_tall.comp -o shaders\wc_tall.comp.spv || goto :shader_error
echo Compiling WaterCore GPU kernel wc_surface...
%GLSLANG% -V -Ishaders shaders\wc_surface.comp -o shaders\wc_surface.comp.spv || goto :shader_error
echo Compiling WaterCore GPU kernel wc_surface_readback (counted sparse-list host writes)...
%GLSLANG% -V -Ishaders shaders\wc_surface_readback.comp -o shaders\wc_surface_readback.comp.spv || goto :shader_error
echo Compiling WaterCore GPU kernel wc_surface_mesh (29 S1: the surface mesh on the device)...
%GLSLANG% -V -Ishaders shaders\wc_surface_mesh.comp -o shaders\wc_surface_mesh.comp.spv || goto :shader_error
echo Compiling WaterCore GPU kernel wc_body_pressure (31 M4: pressure windows for the debris)...
%GLSLANG% -V -Ishaders shaders\wc_body_pressure.comp -o shaders\wc_body_pressure.comp.spv || goto :shader_error
echo Compiling MatSim GPU kernels (docs/MaterialSimPlan.md P1b/6d: block rules + sleep mask + pressure head field)...
%GLSLANG% -V -Ishaders shaders\matsim_block.comp -o shaders\matsim_block.comp.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\matsim_dilate.comp -o shaders\matsim_dilate.comp.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\matsim_pressure.comp -o shaders\matsim_pressure.comp.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\matsim_pbf.comp -o shaders\matsim_pbf.comp.spv || goto :shader_error
echo Compiling voxel-foundation face builder (docs/VoxelFoundationPlan.md F2.1)...
%GLSLANG% -V -Ishaders shaders\voxfound_faces.comp -o shaders\voxfound_faces.comp.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\voxfound_cull.comp -o shaders\voxfound_cull.comp.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\voxfound_lod.comp -o shaders\voxfound_lod.comp.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\voxfound_fracture.comp -o shaders\voxfound_fracture.comp.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\voxfound_bodies.comp -o shaders\voxfound_bodies.comp.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\voxfound_bodies_fused.comp -o shaders\voxfound_bodies_fused.comp.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\voxfound_bodies_primal.comp -o shaders\voxfound_bodies_primal.comp.spv || goto :shader_error
%GLSLANG% -V -I. shaders\voxfound_face.vert -o shaders\voxfound_face.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\voxfound_face_mdi.vert -o shaders\voxfound_face_mdi.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\voxfound_foliage.vert -o shaders\voxfound_foliage.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\voxfound_face_shadow.vert -o shaders\voxfound_face_shadow.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\voxfound_face_shadow_lod.vert -o shaders\voxfound_face_shadow_lod.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\voxfound_face_shadow_lod.frag -o shaders\voxfound_face_shadow_lod.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\voxfound_leafmass.frag -o shaders\voxfound_leafmass.frag.spv || goto :shader_error
%GLSLANG% -V -I. shaders\voxfound_foliage_shadow.vert -o shaders\voxfound_foliage_shadow.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\voxfound_body.vert -o shaders\voxfound_body.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\voxfound_body_shadow.vert -o shaders\voxfound_body_shadow.vert.spv || goto :shader_error
echo Compiling water surface mesh shaders...
%GLSLANG% -V -I. shaders\water_surface.vert -o shaders\water_surface.vert.spv || goto :shader_error
%GLSLANG% -V -Ishaders shaders\water_surface_pull.vert -o shaders\water_surface_pull.vert.spv || goto :shader_error
%GLSLANG% -V -I. shaders\water_surface.frag -o shaders\water_surface.frag.spv || goto :shader_error


echo Compiling grass vertex shader...
%GLSLANG% -V -I. shaders\grass.vert -o shaders\grass.vert.spv || goto :shader_error

echo Compiling grass shadow vertex shader...
%GLSLANG% -V -I. shaders\grass_shadow.vert -o shaders\grass_shadow.vert.spv
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: Failed to compile grass_shadow.vert
    exit /b 1
)

echo Compiling grass shadow fragment shader...
%GLSLANG% -V -I. shaders\grass_shadow.frag -o shaders\grass_shadow.frag.spv
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: Failed to compile grass_shadow.frag
    exit /b 1
)

echo Compiling grass fragment shader...
%GLSLANG% -V -I. shaders\grass.frag -o shaders\grass.frag.spv || goto :shader_error

echo Compiling foliage vertex shader...
%GLSLANG% -V -I. shaders\foliage.vert -o shaders\foliage.vert.spv || goto :shader_error

echo Compiling kinematic foliage vertex shader...
%GLSLANG% -V -I. shaders\foliage_kinematic.vert -o shaders\foliage_kinematic.vert.spv || goto :shader_error

echo Compiling foliage fragment shader...
%GLSLANG% -V -I. shaders\foliage.frag -o shaders\foliage.frag.spv || goto :shader_error
echo Compiling foliage shadow vertex shader...
%GLSLANG% -V -I. shaders\foliage_shadow.vert -o shaders\foliage_shadow.vert.spv || goto :shader_error

echo Compiling foliage shadow fragment shader...
%GLSLANG% -V -I. shaders\foliage_shadow.frag -o shaders\foliage_shadow.frag.spv || goto :shader_error

echo Compiling far terrain vertex shader...
%GLSLANG% -V -I. shaders\far_terrain.vert -o shaders\far_terrain.vert.spv || goto :shader_error

echo Compiling far terrain fragment shader...
%GLSLANG% -V -I. shaders\far_terrain.frag -o shaders\far_terrain.frag.spv || goto :shader_error

echo Compiling far tree vertex shader...
%GLSLANG% -V -I. shaders\far_tree.vert -o shaders\far_tree.vert.spv || goto :shader_error

echo Compiling far tree fragment shader...
%GLSLANG% -V -I. shaders\far_tree.frag -o shaders\far_tree.frag.spv || goto :shader_error

echo Compiling far tree mesh vertex shader...
%GLSLANG% -V -I. shaders\far_tree_mesh.vert -o shaders\far_tree_mesh.vert.spv || goto :shader_error

echo Compiling far tree mesh fragment shader...
%GLSLANG% -V -I. shaders\far_tree_mesh.frag -o shaders\far_tree_mesh.frag.spv || goto :shader_error

echo Compiling far terrain shadow vertex shader...
%GLSLANG% -V -I. shaders\far_terrain_shadow.vert -o shaders\far_terrain_shadow.vert.spv || goto :shader_error

echo Compiling far tree mesh shadow vertex shader...
%GLSLANG% -V -I. shaders\far_tree_mesh_shadow.vert -o shaders\far_tree_mesh_shadow.vert.spv || goto :shader_error

REM Record the source hashes these .spv were built from, so a later edit to a shared include
REM (lighting.glsl is #included by eleven shaders) cannot silently leave them stale. See
REM tools/shader_manifest.py -- this is the guard for the bug that shipped a pink world.
python "%~dp0tools\shader_manifest.py" --update
if %errorlevel% neq 0 echo WARNING: could not update shaders\shader_manifest.json ^(is python on PATH?^)

REM Reached only if EVERY compile above returned 0 -- each failure exits before here, so the
REM manifest above is never recorded over a failed build. That is what keeps
REM `shader_manifest.py --check` honest: a failed build leaves the OLD manifest against NEW
REM sources, so --check reddens by itself. No separate guard needed.
echo All shaders compiled successfully!
exit /b 0

:shader_error
REM TOP-LEVEL on purpose. `exit /b 1` inside a `||` block nested inside an outer
REM parenthesised block halts the script but returns exit code 0 -- verified with a
REM minimal repro. Jumping out to a top-level label is what makes the failure visible to
REM callers. The compiler has already printed the real error above; this is the exit status.
echo.
echo BUILD FAILED: a shader did not compile. The .spv on disk is STALE -- do not commit.
if not defined SHADERS_NONINTERACTIVE pause
exit /b 1
REM pause
