#include "graphics/AnimationSystem.h"
#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace Phyxel {

    // Parse cache shared by loadFromFile / prewarm / invalidateCache. Keyed by the
    // exact path string; the parse is a pure function of the file contents, so a
    // cached entry is valid until the file changes — which only invalidateCache()
    // knows about (hot reload, A0 #7).
    namespace {
        struct CachedAnim { Skeleton skeleton; std::vector<AnimationClip> clips; VoxelModel model; };
        std::mutex s_animCacheMutex;
        std::unordered_map<std::string, CachedAnim> s_animCache;
    }

    void AnimationSystem::invalidateCache(const std::string& filePath) {
        std::lock_guard<std::mutex> lock(s_animCacheMutex);
        if (filePath.empty()) s_animCache.clear();
        else s_animCache.erase(filePath);
    }

    bool AnimationSystem::loadFromFile(const std::string& filePath, Skeleton& outSkeleton, std::vector<AnimationClip>& outClips, VoxelModel& outModel) {
        // Parse cache: the .anim text parser below is O(lines) but pays heavy
        // per-line std::stringstream cost — parsing humanoid.anim (76 clips of
        // keyframes) takes ~5s in Debug. The result is fully determined by the
        // file contents, so cache it by path and clone on subsequent loads.
        // Without this, every character spawn re-parsed from disk on the main
        // thread → a ~5s whole-app freeze per spawn.
        {
            std::lock_guard<std::mutex> lock(s_animCacheMutex);
            auto it = s_animCache.find(filePath);
            if (it != s_animCache.end()) {
                outSkeleton = it->second.skeleton;
                outClips    = it->second.clips;
                outModel    = it->second.model;
                return true;
            }
        }

        std::ifstream file(filePath);
        if (!file.is_open()) {
            std::cerr << "Failed to open animation file: " << filePath << std::endl;
            return false;
        }

        std::string line;
        std::string token;

        while (std::getline(file, line)) {
            if (line.empty()) continue;
            std::stringstream ss(line);
            ss >> token;

            if (token == "SKELETON") {
                int boneCount;
                std::getline(file, line); // BoneCount N
                std::stringstream ss2(line);
                std::string temp;
                ss2 >> temp >> boneCount;

                for (int i = 0; i < boneCount; ++i) {
                    std::getline(file, line);
                    std::stringstream ssBone(line);
                    std::string boneToken;
                    int id, parentId;
                    std::string name;
                    glm::vec3 pos, scale;
                    glm::quat rot;

                    ssBone >> boneToken >> id >> name >> parentId 
                           >> pos.x >> pos.y >> pos.z 
                           >> rot.x >> rot.y >> rot.z >> rot.w 
                           >> scale.x >> scale.y >> scale.z;

                    outSkeleton.addBone(name, parentId, pos, rot, scale);
                }
            }
            else if (token == "MODEL") {
                int boxCount;
                std::getline(file, line); // BoxCount N
                std::stringstream ss2(line);
                std::string temp;
                ss2 >> temp >> boxCount;

                for (int i = 0; i < boxCount; ++i) {
                    std::getline(file, line);
                    std::stringstream ssBox(line);
                    std::string boxToken;
                    int id;
                    glm::vec3 size, center;
                    
                    ssBox >> boxToken >> id >> size.x >> size.y >> size.z >> center.x >> center.y >> center.z;

                    BoneShape shape;
                    shape.boneId = id;
                    shape.size = size;
                    shape.offset = center;
                    // Optional trailing "r g b": explicit box color (tusks,
                    // claws, ...) overriding the bone's appearance color.
                    glm::vec3 rgb;
                    if (ssBox >> rgb.r >> rgb.g >> rgb.b) {
                        shape.color = glm::vec4(rgb, 1.0f);
                        // Optional "roughness metallic" after the color (import_character keeps the source PBR).
                        glm::vec2 rm;
                        if (ssBox >> rm.x >> rm.y)
                            shape.surface = glm::clamp(rm, glm::vec2(0.0f), glm::vec2(1.0f));
                    }
                    outModel.shapes.push_back(shape);
                }
            }
            else if (token == "ANIMATION") {
                AnimationClip clip;
                ss >> clip.name;

                // Duration
                std::getline(file, line);
                std::stringstream ssDur(line);
                std::string durToken;
                ssDur >> durToken >> clip.duration;

                // Next line is either Speed (optional) or BoneChannelCount
                std::getline(file, line);
                std::stringstream ssPeek(line);
                std::string peekToken;
                ssPeek >> peekToken;
                
                if (peekToken == "Speed") {
                    ssPeek >> clip.speed;
                    // Read the next line (RootMotion or BoneChannelCount)
                    std::getline(file, line);
                    std::stringstream ssRepeek(line);
                    ssRepeek >> peekToken;
                }
                // else: line already contains either RootMotion or BoneChannelCount

                if (peekToken == "RootMotion") {
                    clip.useRootMotion = true;
                    int x, y, z;
                    std::stringstream ssRm(line);
                    std::string rmToken;
                    ssRm >> rmToken >> x >> y >> z;
                    clip.rootMotionAxes = {x != 0, y != 0, z != 0};
                    // Read the actual BoneChannelCount line
                    std::getline(file, line);
                }
                // else: line already contains BoneChannelCount

                std::stringstream ssCount(line);
                std::string countToken;
                int channelCount;
                ssCount >> countToken >> channelCount;

                if (countToken != "BoneChannelCount") {
                    std::cerr << "Error loading animation '" << clip.name << "': Expected BoneChannelCount, got '" << countToken << "'" << std::endl;
                    // Skip this animation or return false?
                    // For now, let's try to continue but warn, though it will likely fail.
                }

                for (int i = 0; i < channelCount; ++i) {
                    std::getline(file, line);
                    std::stringstream ssCh(line);
                    std::string chToken;
                    int boneId, posCount, rotCount, scaleCount;
                    ssCh >> chToken >> boneId >> posCount >> rotCount >> scaleCount;

                    AnimationChannel channel;
                    channel.boneId = boneId;

                    for (int k = 0; k < posCount; ++k) {
                        std::getline(file, line);
                        std::stringstream ssKey(line);
                        std::string keyToken;
                        PositionKeyframe key;
                        ssKey >> keyToken >> key.time >> key.value.x >> key.value.y >> key.value.z;
                        channel.positionKeys.push_back(key);
                    }

                    for (int k = 0; k < rotCount; ++k) {
                        std::getline(file, line);
                        std::stringstream ssKey(line);
                        std::string keyToken;
                        RotationKeyframe key;
                        ssKey >> keyToken >> key.time >> key.value.x >> key.value.y >> key.value.z >> key.value.w;
                        channel.rotationKeys.push_back(key);
                    }

                    for (int k = 0; k < scaleCount; ++k) {
                        std::getline(file, line);
                        std::stringstream ssKey(line);
                        std::string keyToken;
                        ScaleKeyframe key;
                        ssKey >> keyToken >> key.time >> key.value.x >> key.value.y >> key.value.z;
                        channel.scaleKeys.push_back(key);
                    }

                    clip.channels.push_back(channel);
                }
                outClips.push_back(clip);
            }
        }

        // Populate the cache so the next load of this file is a cheap copy.
        {
            std::lock_guard<std::mutex> lock(s_animCacheMutex);
            s_animCache[filePath] = CachedAnim{outSkeleton, outClips, outModel};
        }
        return true;
    }

    void AnimationSystem::prewarm(const std::string& filePath) {
        // Parse into throwaway outputs purely to populate the static parse cache
        // owned by loadFromFile. loadFromFile touches no instance state, so a
        // temporary instance is safe.
        AnimationSystem tmp;
        Skeleton sk;
        std::vector<AnimationClip> clips;
        VoxelModel model;
        tmp.loadFromFile(filePath, sk, clips, model);
    }

    template<typename T>
    int AnimationSystem::findKeyframeIndex(const std::vector<T>& keys, float time) {
        // Keys are authored in ascending time order, so binary-search for the
        // segment [keys[idx], keys[idx+1]) containing `time`. This preserves the
        // old linear-scan semantics (return the index of the key at or before
        // `time`, clamped to the valid range) without the O(n) scan that ran per
        // bone, per channel, every frame.
        if (keys.size() <= 1) return 0;
        auto it = std::upper_bound(keys.begin(), keys.end(), time,
            [](float t, const T& k) { return t < k.time; });
        int idx = static_cast<int>(it - keys.begin()) - 1;
        if (idx < 0) idx = 0;
        if (idx > static_cast<int>(keys.size()) - 1) idx = static_cast<int>(keys.size()) - 1;
        return idx;
    }

    glm::vec3 AnimationSystem::sampleBonePosition(const AnimationClip& clip, int boneId, float time, bool loop,
                                                  const glm::vec3& fallback) {
        float t = time;
        if (loop && clip.duration > 0.0f) t = fmod(time, clip.duration);
        else if (clip.duration > 0.0f) t = std::min(time, clip.duration);
        for (const auto& channel : clip.channels)
            if (channel.boneId == boneId)
                return channel.positionKeys.empty() ? fallback : interpolatePosition(channel.positionKeys, t);
        return fallback;
    }

    glm::vec3 AnimationSystem::interpolatePosition(const std::vector<PositionKeyframe>& keys, float time) {
        if (keys.empty()) return glm::vec3(0.0f);
        if (keys.size() == 1) return keys[0].value;

        int p0Index = findKeyframeIndex(keys, time);
        int p1Index = p0Index + 1;
        
        if (p1Index >= keys.size()) return keys[p0Index].value;

        float scaleFactor = (time - keys[p0Index].time) / (keys[p1Index].time - keys[p0Index].time);
        return glm::mix(keys[p0Index].value, keys[p1Index].value, scaleFactor);
    }

    glm::quat AnimationSystem::interpolateRotation(const std::vector<RotationKeyframe>& keys, float time) {
        if (keys.empty()) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        if (keys.size() == 1) return keys[0].value;

        int p0Index = findKeyframeIndex(keys, time);
        int p1Index = p0Index + 1;

        if (p1Index >= keys.size()) return keys[p0Index].value;

        float scaleFactor = (time - keys[p0Index].time) / (keys[p1Index].time - keys[p0Index].time);
        return glm::slerp(keys[p0Index].value, keys[p1Index].value, scaleFactor);
    }

    glm::vec3 AnimationSystem::interpolateScale(const std::vector<ScaleKeyframe>& keys, float time) {
        if (keys.empty()) return glm::vec3(1.0f);
        if (keys.size() == 1) return keys[0].value;

        int p0Index = findKeyframeIndex(keys, time);
        int p1Index = p0Index + 1;

        if (p1Index >= keys.size()) return keys[p0Index].value;

        float scaleFactor = (time - keys[p0Index].time) / (keys[p1Index].time - keys[p0Index].time);
        return glm::mix(keys[p0Index].value, keys[p1Index].value, scaleFactor);
    }

    void AnimationSystem::updateAnimation(Skeleton& skeleton, const AnimationClip& clip, float time, bool loop) {
        float animTime = time;
        if (loop && clip.duration > 0.0f) {
            animTime = fmod(time, clip.duration);
        } else if (clip.duration > 0.0f) {
            animTime = std::min(time, clip.duration);
        }

        for (const auto& channel : clip.channels) {
            if (channel.boneId >= 0 && channel.boneId < skeleton.bones.size()) {
                Bone& bone = skeleton.bones[channel.boneId];
                
                if (!channel.positionKeys.empty())
                    bone.currentPosition = interpolatePosition(channel.positionKeys, animTime);
                
                if (!channel.rotationKeys.empty())
                    bone.currentRotation = interpolateRotation(channel.rotationKeys, animTime);
                
                if (!channel.scaleKeys.empty())
                    bone.currentScale = interpolateScale(channel.scaleKeys, animTime);
            }
        }
    }

    void AnimationSystem::blendAnimation(Skeleton& skeleton, 
                                       const AnimationClip& clipA, float timeA, bool loopA,
                                       const AnimationClip& clipB, float timeB, bool loopB,
                                       float blendFactor) {
        
        float tA = timeA;
        if (loopA && clipA.duration > 0.0f) tA = fmod(timeA, clipA.duration);
        else if (clipA.duration > 0.0f) tA = std::min(timeA, clipA.duration);

        float tB = timeB;
        if (loopB && clipB.duration > 0.0f) tB = fmod(timeB, clipB.duration);
        else if (clipB.duration > 0.0f) tB = std::min(timeB, clipB.duration);

        // Optimization: Build quick lookup for channels? 
        // For now, simple linear search is likely fast enough for < 100 bones
        
        for (auto& bone : skeleton.bones) {
            // Get Pose A
            glm::vec3 posA = bone.localPosition;
            glm::quat rotA = bone.localRotation;
            glm::vec3 scaleA = bone.localScale;

            bool foundA = false;
            for (const auto& channel : clipA.channels) {
                if (channel.boneId == bone.id) {
                    if (!channel.positionKeys.empty()) posA = interpolatePosition(channel.positionKeys, tA);
                    if (!channel.rotationKeys.empty()) rotA = interpolateRotation(channel.rotationKeys, tA);
                    if (!channel.scaleKeys.empty()) scaleA = interpolateScale(channel.scaleKeys, tA);
                    foundA = true;
                    break;
                }
            }

            // Get Pose B
            glm::vec3 posB = bone.localPosition;
            glm::quat rotB = bone.localRotation;
            glm::vec3 scaleB = bone.localScale;

            bool foundB = false;
            for (const auto& channel : clipB.channels) {
                if (channel.boneId == bone.id) {
                    if (!channel.positionKeys.empty()) posB = interpolatePosition(channel.positionKeys, tB);
                    if (!channel.rotationKeys.empty()) rotB = interpolateRotation(channel.rotationKeys, tB);
                    if (!channel.scaleKeys.empty()) scaleB = interpolateScale(channel.scaleKeys, tB);
                    foundB = true;
                    break;
                }
            }

            // Blend
            if (foundA || foundB) {
                bone.currentPosition = glm::mix(posA, posB, blendFactor);
                bone.currentRotation = glm::slerp(rotA, rotB, blendFactor);
                bone.currentScale = glm::mix(scaleA, scaleB, blendFactor);
            } else {
                // Neither animates this bone, reset to bind pose
                bone.currentPosition = bone.localPosition;
                bone.currentRotation = bone.localRotation;
                bone.currentScale = bone.localScale;
            }
        }
    }

    void AnimationSystem::updateGlobalTransforms(Skeleton& skeleton) {
        for (auto& bone : skeleton.bones) {
            glm::mat4 localTransform = glm::mat4(1.0f);
            localTransform = glm::translate(localTransform, bone.currentPosition);
            localTransform = localTransform * glm::mat4_cast(bone.currentRotation);
            localTransform = glm::scale(localTransform, bone.currentScale);

            if (bone.parentId == -1) {
                bone.globalTransform = localTransform;
            } else {
                bone.globalTransform = skeleton.bones[bone.parentId].globalTransform * localTransform;
            }
        }
    }
}
