#include "ViewDependentState.hpp"

namespace mars
{
    namespace vsg_graphics
    {

        using namespace vsg;

        class TraverseChildrenOfNode : public Inherit<Node, TraverseChildrenOfNode>
        {
        public:
            explicit TraverseChildrenOfNode(Node* in_node) :
                node(in_node) {}

            observer_ptr<Node> node;

            template<class N, class V>
            static void t_traverse(N& in_node, V& visitor)
                {
                    if (auto ref_node = in_node.node.ref_ptr()) ref_node->traverse(visitor);
                }

            void traverse(Visitor& visitor) override { t_traverse(*this, visitor); }
            void traverse(ConstVisitor& visitor) const override { t_traverse(*this, visitor); }
            void traverse(RecordTraversal& visitor) const override { t_traverse(*this, visitor); }
        };

        inline double Cpractical(double n, double f, double i, double m, double lambda)
        {
            double Clog = n * std::pow((f / n), (i / m));
            double Cuniform = n + (f - n) * (i / m);
            return Clog * lambda + Cuniform * (1.0 - lambda);
        };

        ViewDependentState::ViewDependentState(vsg::View* in_view) :
            Inherit(in_view)
        {
            //fprintf(stdout, "create own view dependent state .................................... \n");
        }

        void ViewDependentState::init(vsg::ResourceRequirements& requirements)
        {
            if (lightData) return;

            worldTransformUniform = WorldTransformUniformValue::create();
            worldTransformUniform->setValue("name", "worldTransform");
            worldTransformUniform->properties.dataVariance = vsg::DataVariance::DYNAMIC_DATA_TRANSFER_AFTER_RECORD;
            // The requirements are shared by all views of a compile, so changed values
            // are restored after the base class has created the shadow map resources.
            const auto numShadowMapsRange = requirements.numShadowMapsRange;
            const auto requiredShadowMapSize = requirements.shadowMapSize;


            if ((view->features & vsg::RECORD_SHADOW_MAPS) == 0)
            {
                // Views without RECORD_SHADOW_MAPS (background, overlay) must not get shadow maps:
                // vsg::ViewDependentState::init() creates the shadow render graphs whenever
                // maxShadowMaps > 0 (e.g. due to the minimum of ResourceHints::numShadowMapsRange),
                // but compile() only creates their framebuffers with RECORD_SHADOW_MAPS.
                // The CompileTraversal then compiles pipelines for a RenderGraph without
                // RenderPass, which crashes in GraphicsPipeline::Implementation.
                requirements.numShadowMapsRange = {0, 0};
                vsg::ViewDependentState::init(requirements);
                requirements.numShadowMapsRange = numShadowMapsRange;
            }
            else  if (shadowMapSize.x > 0 && shadowMapSize.y > 0)
            {
                // ResourceRequirements::apply(ResourceHints) merges the hint with
                // std::max(default 2048, hint), so sizes below 2048 from the ResourceHints
                // are ignored. Set the configured size directly instead.
                requirements.shadowMapSize = shadowMapSize;
            }

            vsg::ViewDependentState::init(requirements);

            requirements.numShadowMapsRange = numShadowMapsRange;
            requirements.shadowMapSize = requiredShadowMapSize;

            if (shadowDepthImage && (view->features & vsg::RECORD_SHADOW_MAPS) != 0)
            {
                fprintf(stderr, "ViewDependentState: %u shadow maps of %ux%u texels\n",
                        static_cast<unsigned int>(shadowMaps.size()),
                        shadowDepthImage->extent.width, shadowDepthImage->extent.height);
            }

            // fixed binding, independent of the number of bindings the VSG version creates
            unsigned int binding = WORLD_TRANSFORM_BINDING;
            //unsigned int binding = descriptorSetLayout->bindings.size();

            auto worldTransformUniformDescriptor = vsg::DescriptorBuffer::create(worldTransformUniform, binding, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
            descriptorSetLayout->bindings.push_back({binding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
            descriptorSet->descriptors.push_back(worldTransformUniformDescriptor);
        }

        void ViewDependentState::traverse(vsg::RecordTraversal& rt) const
        {
            worldTransformUniform->value().projInverse = view->camera->projectionMatrix->inverse();
            worldTransformUniform->value().viewInverse = view->camera->viewMatrix->inverse();
            VkViewport& viewport = view->camera->viewportState->viewports[0];
            worldTransformUniform->value().viewport = vsg::vec4(viewport.x, viewport.y, viewport.width, viewport.height);
            worldTransformUniform->dirty();

            // we copied the original traverse since we update the near plane generation for shadow views
            // would be to rely on the originial implementation:
            //vsg::ViewDependentState::traverse(rt);

            //GPU_INSTRUMENTATION_L1_NC(rt.instrumentation, *rt.getCommandBuffer(), "ViewDependentState", COLOR_RECORD_L1);
            CPU_INSTRUMENTATION_L1_NC(rt.instrumentation, "ViewDependentState", COLOR_RECORD_L1);

            if ((view->features & (RECORD_LIGHTS | RECORD_SHADOW_MAPS)) == 0 || !lightData) return;
            const bool recordShadowMaps = (view->features & RECORD_SHADOW_MAPS) != 0;

            // useful reference : https://learn.microsoft.com/en-us/windows/win32/dxtecharts/cascaded-shadow-maps
            // PCF filtering : https://github.com/SaschaWillems/Vulkan/issues/231
            // sampler2DArrayShadow
            // https://registry.khronos.org/vulkan/specs/1.3-extensions/man/html/VkPipelineDepthStencilStateCreateInfo.html
            // https://registry.khronos.org/vulkan/specs/1.3-extensions/man/html/vkCmdSetDepthBoundsTestEnable.html
            //
            // Game industry SIGGRAPH presentation
            // https://www.realtimeshadows.com/sites/default/files/Playing%20with%20Real-Time%20Shadows_0.pdf
            //
            // Soft shadows:
            // https://ogldev.org/www/tutorial42/tutorial42.html
            // https://developer.download.nvidia.com/shaderlibrary/docs/shadow_PCSS.pdf
            // https://andrew-pham.blog/2019/08/03/percentage-closer-soft-shadows/
            // https://github.com/vsgopenmw-dev/vsgopenmw/blob/master/files/shaders/lib/view/shadow.glsl

            bool requiresPerRenderShadowMaps = false;
            uint32_t shadowMapIndex = 0;
            uint32_t numShadowMaps = recordShadowMaps ? static_cast<uint32_t>(shadowMaps.size()) : 0;
            if (preRenderSwitch)
                preRenderSwitch->setAllChildren(false);
            else
                numShadowMaps = 0;

            auto computeFrustumBounds = [&](double n, double f, const dmat4& clipToWorld) -> dbox {
                dbox bounds;
                bounds.add(clipToWorld * dvec3(-1.0, -1.0, n));
                bounds.add(clipToWorld * dvec3(-1.0, 1.0, n));
                bounds.add(clipToWorld * dvec3(1.0, -1.0, n));
                bounds.add(clipToWorld * dvec3(1.0, 1.0, n));
                bounds.add(clipToWorld * dvec3(-1.0, -1.0, f));
                bounds.add(clipToWorld * dvec3(-1.0, 1.0, f));
                bounds.add(clipToWorld * dvec3(1.0, -1.0, f));
                bounds.add(clipToWorld * dvec3(1.0, 1.0, f));

                return bounds;
            };

            // clip against near plane
            // Converting between homogeneous coordinates and Cartesian coordinates can turn internal line segments
            // (the section of the line between two points) into external line segments (the line except the part
            // between the points). In particular, this happens for ones that cross the near plane of a perspective
            // projection. This function therefore excludes the section of the frustum on the wrong side of the near
            // plane, sidestepping the problem, and avoiding giving infinite bounds for infinite external line segments.
            auto computeFrustumBoundsClipped = [&](double n, double f, const dmat4& clipToWorld) -> dbox {
                std::array<dvec4, 8> corners{{
                        clipToWorld * dvec4(-1.0, -1.0, n, 1.0),
                        clipToWorld * dvec4(-1.0, 1.0, n, 1.0),
                        clipToWorld * dvec4(1.0, -1.0, n, 1.0),
                        clipToWorld * dvec4(1.0, 1.0, n, 1.0),
                        clipToWorld * dvec4(-1.0, -1.0, f, 1.0),
                        clipToWorld * dvec4(-1.0, 1.0, f, 1.0),
                        clipToWorld * dvec4(1.0, -1.0, f, 1.0),
                        clipToWorld * dvec4(1.0, 1.0, f, 1.0),
                    }};
                std::array<std::pair<int, int>, 12> edges{{
                        {0, 1},
                        {1, 3},
                        {3, 2},
                        {2, 0},
                        {0, 4},
                        {1, 5},
                        {2, 6},
                        {3, 7},
                        {4, 5},
                        {5, 7},
                        {7, 6},
                        {6, 4},
                    }};

                dbox bounds;

                std::array<bool, 8> clipped;
                for (unsigned int i = 0; i < corners.size(); ++i)
                {
                    clipped[i] = corners[i].w < corners[i].z;
                    if (!clipped[i])
                        bounds.add(corners[i].xyz / corners[i].w);
                }
                for (const auto& [start, end] : edges)
                {
                    if (clipped[start] != clipped[end])
                    {
                        // add the point where z=w on the line
                        const auto& p1 = corners[start];
                        const auto& p2 = corners[end];
                        double a = (p1.z - p1.w) / (p1.z - p2.z - p1.w + p2.w);
                        dvec4 p = p1 * (1.0 - a) + p2 * a;
                        bounds.add(p.xyz / p.w);
                    }
                }
                return bounds;
            };

            // info("\n\nViewDependentState::traverse(", &rt, ", ", &view, ") numShadowMaps = ", numShadowMaps);

            // cache general view parameters
            auto projectionMatrix = view->camera->projectionMatrix->transform();
            auto viewMatrix = view->camera->viewMatrix->transform();
            auto inverse_viewMatrix = inverse(viewMatrix);
            auto view_direction = normalize(dvec3(0.0, 0.0, -1.0) * (projectionMatrix * viewMatrix));
            auto view_up = normalize(dvec3(0.0, -1.0, 0.0) * (projectionMatrix * viewMatrix));

            auto clipToEye = inverse(projectionMatrix);
            auto n = -(clipToEye * dvec3(0.0, 0.0, 1.0)).z;
            auto f = -(clipToEye * dvec3(0.0, 0.0, 0.0)).z;

            // if regions of interest have been found in the scene graph use them to clamp the near/far values.
            if (!rt.regionsOfInterest.empty())
            {
                dbox eyeSpaceRegionBounds;
                for (auto& [mv, regionOfInterest] : rt.regionsOfInterest)
                {
                    for (auto& v : regionOfInterest->points)
                    {
                        eyeSpaceRegionBounds.add(mv * v);
                    }
                }

                if (eyeSpaceRegionBounds)
                {
                    double regionNear = -eyeSpaceRegionBounds.max.z;
                    double regionFar = -eyeSpaceRegionBounds.min.z;
                    if (regionNear > n) { n = regionNear; }
                    if (regionFar < f) { f = regionFar; }
                }
            }

            // set up the light data
            auto light_itr = lightData->begin();
            uint32_t numLightDataChanges = 0;

            auto assignLightData = [&](const vec4& value) -> void {
                if (*light_itr != value)
                {
                    *light_itr = value;
                    ++numLightDataChanges;
                }
                ++light_itr;
            };

            auto assignLightData4 = [&](float x, float y, float z, float w) -> void {
                vec4 value(x, y, z, w);
                if (*light_itr != value)
                {
                    *light_itr = value;
                    ++numLightDataChanges;
                }
                ++light_itr;
            };

            assignLightData4(static_cast<float>(ambientLights.size()),
                             static_cast<float>(directionalLights.size()),
                             static_cast<float>(pointLights.size()),
                             static_cast<float>(spotLights.size()));

            // lightData requirements = vec4 * (num_ambientLights + 3 * num_directionLights + 3 * num_pointLights + 4 * num_spotLights + 4 * num_shadow_maps)

            for (const auto& entry : ambientLights)
            {
                auto light = entry.second;
                assignLightData4(light->color.r, light->color.g, light->color.b, light->intensity);
            }

            for (auto& [mv, light] : directionalLights)
            {
                // info("   light ", light->className(), ", light->shadowMapCount = ", light->shadowMapCount);

                // assign basic direction light settings to light data
                auto eye_direction = normalize(light->direction * inverse_3x3(mv));
                assignLightData4(light->color.r, light->color.g, light->color.b, light->intensity);
                assignLightData4(static_cast<float>(eye_direction.x), static_cast<float>(eye_direction.y), static_cast<float>(eye_direction.z), 0.0f);

                auto shadowSettings = getActiveShadowSettings(light);
                uint32_t activeNumShadowMaps = shadowSettings ? std::min(shadowSettings->shadowMapCount, numShadowMaps - shadowMapIndex) : 0;
                if (shadowSettings)
                {
                    if (shadowSettings->type_info() == typeid(HardShadows))
                    {
                        assignLightData4(static_cast<float>(activeNumShadowMaps), -1.0f, -1.0f, 0.0f);
                    }
                    else if (shadowSettings->type_info() == typeid(SoftShadows))
                    {
                        const SoftShadows& pcfShadowSettings = static_cast<const SoftShadows&>(*shadowSettings);
                        assignLightData4(static_cast<float>(activeNumShadowMaps), pcfShadowSettings.penumbraRadius, -1.0f, 0.0f);
                    }
                    else if (shadowSettings->type_info() == typeid(PercentageCloserSoftShadows))
                    {
                        assignLightData4(static_cast<float>(activeNumShadowMaps), 0.1f /* todo: calculate blocker search radius */, std::tan(light->angleSubtended / 2), 0.0f);
                    }
                }
                else
                    assignLightData4(0.0f, 0.0f, 0.0f, 0.0f);

                if (activeNumShadowMaps == 0) continue;

                // set up shadow map rendering backend
                requiresPerRenderShadowMaps = true;

                // compute directional light space
                // light direction in world coords
                auto light_direction = normalize(light->direction * (inverse_3x3(mv * inverse_viewMatrix)));
#if 0
                info("   directional light : light direction in world = ", light_direction, ", light->shadowMapCount = ", light->shadowMapCount);
                info("      light->direction in model = ", light->direction);
                info("      view_direction in world = ", view_direction);
                info("      view_up in world = ", view_up);
#endif
                auto light_x_direction = cross(light_direction, view_direction);
                auto light_x_up = cross(light_direction, view_up);

                auto light_x = (length(light_x_direction) > length(light_x_up)) ? normalize(light_x_direction) : normalize(light_x_up);
                auto light_y = cross(light_x, light_direction);
                auto light_z = light_direction;

                // clamp the near and far values
                if (n > maxShadowDistance)
                {
                    // near plane further than maximum shadow distance so no need to generate shadow maps
                    continue;
                }
                if (f > maxShadowDistance)
                {
                    f = maxShadowDistance;
                }

                auto updateCamera = [&](double clip_near_z, double clip_far_z, const dmat4& clipToWorld) -> void {
                    const auto& shadowMap = shadowMaps[shadowMapIndex];
                    preRenderSwitch->children[shadowMapIndex].mask = MASK_ALL;

                    const auto& camera = shadowMap.view->camera;
                    auto lookAt = camera->viewMatrix.cast<LookAt>();
                    auto ortho = camera->projectionMatrix.cast<Orthographic>();

                    if (!lookAt) camera->viewMatrix = lookAt = LookAt::create();
                    if (!ortho) camera->projectionMatrix = ortho = Orthographic::create();

                    auto ws_bounds = computeFrustumBounds(clip_near_z, clip_far_z, clipToWorld);
                    auto sm_eye = (ws_bounds.min + ws_bounds.max) * 0.5 - light_z * (0.5 * length(ws_bounds.max - ws_bounds.min));

                    lookAt->eye = sm_eye;
                    lookAt->center = sm_eye + light_z;
                    lookAt->up = light_y;

                    auto ls_bounds = computeFrustumBounds(clip_near_z, clip_far_z, lookAt->transform() * clipToWorld);
                    ls_bounds.max.z = fmax(ls_bounds.max.z, 10);
                    //ls_bounds.min.z = -10;

                    ortho->left = ls_bounds.min.x;
                    ortho->right = ls_bounds.max.x;
                    ortho->bottom = ls_bounds.min.y;
                    ortho->top = ls_bounds.max.y;
                    ortho->nearDistance = -ls_bounds.max.z;
                    ortho->farDistance = -ls_bounds.min.z;
                    //ortho->nearDistance = -fmax(ls_bounds.max.z, 100); // our near scene is currently limited to 0-100, so to get all near scene objects into the field to render shadows we set the min distance to max -100
                    //ortho->farDistance = -ls_bounds.min.z;

                    dmat4 shadowMapProjView = camera->projectionMatrix->transform() * camera->viewMatrix->transform();
                    double depthRange = ortho->farDistance - ortho->nearDistance;
                    double constantBias = shadowMapBias / depthRange; // 1 cm, unabhängig von der Kaskadengröße
                    dmat4 shadowMapTM = scale(0.5, 0.5, 1.0) * translate(1.0, 1.0, constantBias) * shadowMapProjView * inverse_viewMatrix;
                    //dmat4 shadowMapTM = scale(0.5, 0.5, 1.0) * translate(1.0, 1.0, shadowMapBias) * shadowMapProjView * inverse_viewMatrix;

                    // convert tex gen matrix to float matrix and assign to light data
                    mat4 m(shadowMapTM);

                    assignLightData(m[0]);
                    assignLightData(m[1]);
                    assignLightData(m[2]);
                    assignLightData(m[3]);

                    // info("m = ", m);

                    m = inverse(m);

                    assignLightData(m[0]);
                    assignLightData(m[1]);
                    assignLightData(m[2]);
                    assignLightData(m[3]);

                    // advance to the next shadowMap
                    shadowMapIndex++;
                };

#if 0
                info("     light_x = ", light_x);
                info("     light_y = ", light_y);
                info("     light_z = ", light_z);
#endif

#if 0
                double range = f - n;
                info("    n = ", n, ", f = ", f, ", range = ", range);
#endif
                auto clipToWorld = inverse(projectionMatrix * viewMatrix);

                if (activeNumShadowMaps > 1)
                {
                    double m = static_cast<double>(activeNumShadowMaps);
                    for (double i = 0; i < m; i += 1.0)
                    {
                        dvec3 eye_near(0.0, 0.0, -Cpractical(n, f, i, m, lambda));
                        dvec3 eye_far(0.0, 0.0, -Cpractical(n, f, i + 1.0, m, lambda));

                        auto clip_near = projectionMatrix * eye_near;
                        auto clip_far = projectionMatrix * eye_far;

                        updateCamera(clip_near.z, clip_far.z, clipToWorld);
                    }
                }
                else
                {
                    dvec3 eye_near(0.0, 0.0, -n);
                    dvec3 eye_far(0.0, 0.0, -f);

                    auto clip_near = projectionMatrix * eye_near;
                    auto clip_far = projectionMatrix * eye_far;

                    updateCamera(clip_near.z, clip_far.z, clipToWorld);
                }
            }

            for (auto& [mv, light] : pointLights)
            {
                auto eye_position = mv * light->position;
                assignLightData4(light->color.r, light->color.g, light->color.b, light->intensity);
                assignLightData4(static_cast<float>(eye_position.x), static_cast<float>(eye_position.y), static_cast<float>(eye_position.z), 0.0f);
            }

            for (auto& [mv, light] : spotLights)
            {
                auto eye_position = mv * light->position;
                auto eye_direction = normalize(light->direction * inverse_3x3(mv));
                float cos_innerAngle = static_cast<float>(cos(light->innerAngle));
                float cos_outerAngle = static_cast<float>(cos(light->outerAngle));
                assignLightData4(light->color.r, light->color.g, light->color.b, light->intensity);
                assignLightData4(static_cast<float>(eye_position.x), static_cast<float>(eye_position.y), static_cast<float>(eye_position.z), cos_innerAngle);
                assignLightData4(static_cast<float>(eye_direction.x), static_cast<float>(eye_direction.y), static_cast<float>(eye_direction.z), cos_outerAngle);

                auto shadowSettings = getActiveShadowSettings(light);
                uint32_t activeNumShadowMaps = shadowSettings ? std::min(shadowSettings->shadowMapCount, numShadowMaps - shadowMapIndex) : 0;
                if (shadowSettings)
                {
                    if (shadowSettings->type_info() == typeid(HardShadows))
                    {
                        assignLightData4(static_cast<float>(activeNumShadowMaps), -1.0f, -1.0f, 0.0f);
                    }
                    else if (shadowSettings->type_info() == typeid(SoftShadows))
                    {
                        const SoftShadows& pcfShadowSettings = static_cast<const SoftShadows&>(*shadowSettings);
                        assignLightData4(static_cast<float>(activeNumShadowMaps), pcfShadowSettings.penumbraRadius, -1.0f, 0.0f);
                    }
                    else if (shadowSettings->type_info() == typeid(PercentageCloserSoftShadows))
                    {
                        assignLightData4(static_cast<float>(activeNumShadowMaps), 0.1f /* todo: calculate blocker search radius */, static_cast<float>(light->radius), 0.0f);
                    }
                }
                else
                    assignLightData4(0.0f, 0.0f, 0.0f, 0.0f);

                if (activeNumShadowMaps == 0) continue;

                // set up shadow map rendering backend
                requiresPerRenderShadowMaps = true;

                // compute spot light space
                // light direction in world coords
                auto light_direction = normalize(light->direction * (inverse_3x3(mv * inverse_viewMatrix)));
                auto light_position = inverse_viewMatrix * mv * light->position;
#if 0
                info("   spot light : light direction in world = ", light_direction, ", light->shadowMapCount = ", light->shadowMapCount);
                info("      light->direction in model = ", light->direction);
                info("      view_direction in world = ", view_direction);
                info("      view_up in world = ", view_up);
#endif
                auto light_x_direction = cross(light_direction, view_direction);
                auto light_x_up = cross(light_direction, view_up);

                auto light_x = (length(light_x_direction) > length(light_x_up)) ? normalize(light_x_direction) : normalize(light_x_up);
                auto light_y = cross(light_x, light_direction);
                auto light_z = light_direction;

                // clamp the near and far values
                if (n > maxShadowDistance)
                {
                    // near plane further than maximum shadow distance so no need to generate shadow maps
                    continue;
                }
                if (f > maxShadowDistance)
                {
                    f = maxShadowDistance;
                }

                auto light_outerAngle = light->outerAngle;
                auto light_intensity = light->intensity;

                auto updateCamera = [&](double clip_near_z, double clip_far_z, const dmat4& clipToWorld) -> void {
                    const auto& shadowMap = shadowMaps[shadowMapIndex];
                    preRenderSwitch->children[shadowMapIndex].mask = MASK_ALL;

                    const auto& camera = shadowMap.view->camera;
                    auto lookAt = camera->viewMatrix.cast<LookAt>();
                    auto relativeProjection = camera->projectionMatrix.cast<RelativeProjection>();

                    if (!lookAt) camera->viewMatrix = lookAt = LookAt::create();
                    if (!relativeProjection) camera->projectionMatrix = relativeProjection = RelativeProjection::create(dmat4{}, Perspective::create());

                    auto perspective = relativeProjection->projectionMatrix.cast<Perspective>();

                    lookAt->eye = light_position;
                    lookAt->center = light_position + light_z;
                    lookAt->up = light_y;

                    perspective->aspectRatio = 1.0;
                    perspective->fieldOfViewY = 2.0 * degrees(light_outerAngle);
                    perspective->farDistance = sqrt(light_intensity / 0.001);
                    perspective->nearDistance = perspective->farDistance / 10000.0;

                    dmat4 intermediateProjView = perspective->transform() * camera->viewMatrix->transform();

                    auto ls_bounds = computeFrustumBoundsClipped(clip_near_z, clip_far_z, intermediateProjView * clipToWorld);
                    ls_bounds.min = dvec3(std::max(-1.0, ls_bounds.min.x), std::max(-1.0, ls_bounds.min.y), std::max(0.0, ls_bounds.min.z));
                    ls_bounds.max = dvec3(std::min(1.0, ls_bounds.max.x), std::min(1.0, ls_bounds.max.y), std::min(1.0, ls_bounds.max.z));

                    // we need to use the reverse Z depth range without actually reversing depth, as the previous matrix already does that
                    auto tweakedOrthographic = [](double left, double right, double bottom, double top, double zNear, double zFar) {
                        return dmat4(2.0 / (right - left), 0.0, 0.0, 0.0,
                                     0.0, 2.0 / (top - bottom), 0.0, 0.0,
                                     0.0, 0.0, 1.0 / (zFar - zNear), 0.0,
                                     -(right + left) / (right - left), -(top + bottom) / (top - bottom), -zNear / (zFar - zNear), 1.0);
                    };

                    relativeProjection->matrix = tweakedOrthographic(ls_bounds.min.x, ls_bounds.max.x, ls_bounds.min.y, ls_bounds.max.y, ls_bounds.min.z, ls_bounds.max.z);

                    dmat4 shadowMapProjView = camera->projectionMatrix->transform() * camera->viewMatrix->transform();

                    double depthRange = perspective->farDistance - perspective->nearDistance;
                    double constantBias = shadowMapBias / depthRange; // 1 cm, unabhängig von der Kaskadengröße
                    dmat4 shadowMapTM = scale(0.5, 0.5, 1.0 + shadowMapBias) * translate(1.0, 1.0, 0.0) * shadowMapProjView * inverse_viewMatrix;

                    // convert tex gen matrix to float matrix and assign to light data
                    mat4 m(shadowMapTM);

                    assignLightData(m[0]);
                    assignLightData(m[1]);
                    assignLightData(m[2]);
                    assignLightData(m[3]);

                    // info("m = ", m);

                    m = inverse(m);

                    assignLightData(m[0]);
                    assignLightData(m[1]);
                    assignLightData(m[2]);
                    assignLightData(m[3]);

                    // advance to the next shadowMap
                    shadowMapIndex++;
                };

#if 0
                info("     light_x = ", light_x);
                info("     light_y = ", light_y);
                info("     light_z = ", light_z);
#endif

#if 0
                double range = f - n;
                info("    n = ", n, ", f = ", f, ", range = ", range);
#endif
                auto clipToWorld = inverse(projectionMatrix * viewMatrix);

                if (activeNumShadowMaps > 1)
                {
                    double m = static_cast<double>(activeNumShadowMaps);
                    for (double i = 0; i < m; i += 1.0)
                    {
                        dvec3 eye_near(0.0, 0.0, -Cpractical(n, f, i, m, lambda));
                        dvec3 eye_far(0.0, 0.0, -Cpractical(n, f, i + 1.0, m, lambda));

                        auto clip_near = projectionMatrix * eye_near;
                        auto clip_far = projectionMatrix * eye_far;

                        updateCamera(clip_near.z, clip_far.z, clipToWorld);
                    }
                }
                else
                {
                    dvec3 eye_near(0.0, 0.0, -n);
                    dvec3 eye_far(0.0, 0.0, -f);

                    auto clip_near = projectionMatrix * eye_near;
                    auto clip_far = projectionMatrix * eye_far;

                    updateCamera(clip_near.z, clip_far.z, clipToWorld);
                }
            }

            if (numLightDataChanges > 0)
            {
                lightData->dirty();
            }

            if (requiresPerRenderShadowMaps && preRenderCommandGraph)
            {
                if (rt.instrumentation && !preRenderCommandGraph->instrumentation)
                {
                    preRenderCommandGraph->instrumentation = shareOrDuplicateForThreadSafety(rt.instrumentation);
                }

                // info("ViewDependentState::traverse(RecordTraversal&) doing pre render command graph. shadowMapIndex = ", shadowMapIndex);
                preRenderCommandGraph->accept(rt);
            }

        }
    }
}
