"""MarisSim lab LookDev v1. Execute explicit stages via the editor Python console.
Do not run as a commandlet. Studio is transient. Only the named lab maps can be saved.
"""

import json
from pathlib import Path

import unreal as u

ROOT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent
LAB = "/MarisAssets_Common/Materials/LabPool6x3/"
TEX = "/MarisAssets_Common/Textures/LabPool6x3/"
MAP = "/MarisEnv_Tu160Sim2Real/Maps/"
MAPS = (
    "L_Tu160Sim2RealPool",
    "L_Play2RigidReplay",
    "L_Play2OpticalFixture",
    "L_Play5OpticalFixture",
)
M = u.MaterialEditingLibrary
E = u.EditorAssetLibrary
U = u.EditorLoadingAndSavingUtils
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
actors = u.get_editor_subsystem(u.EditorActorSubsystem)
tools = u.AssetToolsHelpers.get_asset_tools()
SRC = ROOT / "environments/staging/LookDevV1/measured_final"
TARGETS = (
    "M_ConcreteClean",
    "M_Room",
    "M_Floor",
    "M_Galvanized",
    "M_LED_Clean",
    "M_LabWindow",
    "M_Stainless",
    "M_Glass",
    "M_LabWaterSurface",
)


def guard():
    if level.is_in_play_in_editor() or editor.get_game_world():
        raise RuntimeError("Stop PIE before entering LookDev")
    dirty = U.get_dirty_map_packages() + U.get_dirty_content_packages()
    if dirty:
        raise RuntimeError(str(dirty))


def put(a, key, v):
    a.set_editor_property(key, v)


def load(path):
    a = E.load_asset(path)
    if not a:
        raise RuntimeError(path)
    return a


def save(a):
    if not E.save_loaded_asset(a, False):
        raise RuntimeError(a.get_path_name())


def bake():
    guard()
    for key in ("T_Galvanized_BC", "T_Galvanized_R", "T_Galvanized_N"):
        job = u.AssetImportTask()
        job.filename = str(SRC / (key + ".png"))
        job.destination_path = TEX[:-1]
        job.automated = True
        job.replace_existing = True
        job.replace_existing_settings = False
        job.save = False
        tools.import_asset_tasks([job])
        if not job.get_objects():
            raise RuntimeError("No import: " + key)
        tex = load(TEX + key)
        if tex not in job.get_objects():
            raise RuntimeError(job.imported_object_paths)
        normal = key.endswith("_N")
        put(
            tex,
            "compression_settings",
            u.TextureCompressionSettings.TC_NORMALMAP
            if normal
            else u.TextureCompressionSettings.TC_DEFAULT,
        )
        put(tex, "srgb", not (normal or key.endswith("_R")))
        save(tex)
        print(
            key,
            tex.blueprint_get_size_x(),
            tex.blueprint_get_size_y(),
            tex.compression_settings,
            tex.srgb,
        )


def expr(mat, name, x=-400, y=0, **props):
    node = M.create_material_expression(
        mat, getattr(u, "MaterialExpression" + name), x, y
    )
    if not node:
        raise RuntimeError(name)
    for k, v in props.items():
        put(node, k, v)
    return node


def value(mat, v):
    if isinstance(v, tuple):
        return expr(mat, "Constant3Vector", constant=u.LinearColor(*v, 1))
    if isinstance(v, (float, int)):
        return expr(mat, "Constant", r=float(v))
    return v


def connect(a, b, key="", output=""):
    if not M.connect_material_expressions(a, output, b, key):
        raise RuntimeError((a, b, key, M.get_material_expression_input_names(b)))


def attr(mat, key, v, output=""):
    if not M.connect_material_property(
        value(mat, v), output, getattr(u.MaterialProperty, "MP_" + key)
    ):
        raise RuntimeError(key)


def custom(mat, body, dims=1):
    return expr(
        mat,
        "Custom",
        code="float3 P=LWCToFloat(GetWorldPosition(Parameters));\n" + body,
        output_type=getattr(u.CustomMaterialOutputType, "CMOT_FLOAT" + str(dims)),
    )


def sample(mat, texture, uv, sampler="COLOR"):
    node = expr(
        mat,
        "TextureSample",
        texture=load(TEX + texture),
        sampler_type=getattr(u.MaterialSamplerType, "SAMPLERTYPE_" + sampler),
    )
    connect(uv, node, "UVs")
    return node


def mul(mat, a, b):
    n = expr(mat, "Multiply")
    connect(value(mat, a), n, "A")
    connect(value(mat, b), n, "B")
    return n


def finish(mat, phys=None):
    if mat.get_editor_property("phys_material") != phys:
        raise RuntimeError("PM changed")
    M.layout_material_expressions(mat)
    errors = M.recompile_material(mat)
    if errors:
        raise RuntimeError([str(x) for x in errors])
    print("compiled", mat.get_name())


def build(mat, key):
    phys = mat.get_editor_property("phys_material")
    mat.modify()
    M.delete_all_material_expressions(mat)
    if key == "M_ConcreteClean":
        attr(
            mat,
            "BASE_COLOR",
            custom(
                mat,
                """float2 q=P.xy;
float n=frac(sin(dot(floor(q*.97),float2(11.23,19.71)))*12345.67);
float m=.022*sin(q.x*.026+sin(q.y*.058))+.013*cos(q.y*.081-q.x*.084);
return float3(.186,.187,.184)*(1.+m+.055*(n-.5));""",
                3,
            ),
        )
        attr(
            mat,
            "ROUGHNESS",
            custom(mat, "return .327+.022*sin(.091*P.x+.057*P.y)+.015*cos(P.y*.13);"),
        )
        attr(mat, "SPECULAR", 0.46)
        attr(
            mat,
            "NORMAL",
            custom(
                mat,
                "return normalize(float3(.004*sin(P.x*1.81+P.y*2.02),.004*sin(P.y*1.13-P.x*2.13),1));",
                3,
            ),
        )
    elif key == "M_Room":
        attr(
            mat,
            "BASE_COLOR",
            custom(
                mat,
                """float h=frac(sin(dot(floor(P*2.),float3(13.53,35.735,7.7)))*43758.55);
float t=0.016*sin(dot(P,float3(.051,.03,.017)))+0.011*cos(dot(P,float3(.013,.04,.032)));
float blind=(abs(abs(P.y)-441.)<2.4 && P.z>131. && P.z<210.)?1.:0.;
float3 paint=lerp(float3(.628,.61,.587),float3(.392,.367,.345),blind);
return paint*(1+t+.022*(h-.5));""",
                3,
            ),
        )
        attr(
            mat,
            "ROUGHNESS",
            custom(mat, "return .765+.04*sin(P.z*.045+sin(P.y*.12+P.x*.11));"),
        )
        attr(
            mat,
            "NORMAL",
            custom(
                mat,
                "return normalize(float3(.009*sin(P.z*1.37+P.x*1.11),.008*sin(P.z*1.12+P.y*1.98),1));",
                3,
            ),
        )
        attr(
            mat,
            "AMBIENT_OCCLUSION",
            custom(
                mat,
                """float3 D=float3(abs(abs(P.x)-595.),abs(abs(P.y)-445.),min(abs(P.z-310.),abs(P.z+140.)));
float d=max(min(D.x,D.y),min(max(D.x,D.y),D.z));return lerp(.83,1.,smoothstep(0.,17.,d));""",
            ),
        )
    elif key == "M_Floor":
        attr(mat, "BASE_COLOR", (0.168, 0.351, 0.49))
        attr(mat, "ROUGHNESS", 0.48)
    elif key == "M_Galvanized":
        uv = custom(
            mat,
            """float3 n=abs(Parameters.TangentToWorld[2]);
float2 q=n.z>=max(n.x,n.y)?P.xy:(n.x>n.y?P.yz:P.xz);
// Irregular oblique sampling prevents the short measured strip from banding on tall posts.
float2 st=float2(.913*q.x+.407*q.y,-.407*q.x+.913*q.y);
st+=float2(.90*sin(.225*st.y)+.8*cos(.081*st.x),.34*sin(.31*st.x)+.71*cos(.147*st.y));
return st/float2(51.,46.);""",
            2,
        )
        for prop, suffix, stype in [
            ("BASE_COLOR", "BC", "COLOR"),
            ("ROUGHNESS", "R", "LINEAR_COLOR"),
            ("NORMAL", "N", "NORMAL"),
        ]:
            coords = expr(mat, "TextureCoordinate") if suffix == "N" else uv
            attr(
                mat,
                prop,
                sample(mat, "T_Galvanized_" + suffix, coords, stype),
                "R" if suffix == "R" else "",
            )
        attr(mat, "METALLIC", 0.78)
        attr(mat, "SPECULAR", 0.5)
    elif key == "M_LED_Clean":
        attr(mat, "BASE_COLOR", (0.87, 0.87, 0.855))
        attr(
            mat,
            "EMISSIVE_COLOR",
            custom(
                mat,
                """float x=abs(P.x-180.*round(P.x/180.));
float strip=(1.-smoothstep(2.2,3.05,abs(x-5.6)))*(1.-smoothstep(104.,106.,abs(P.y)));
return float3(1.,.988,.961)*(.16+42.*strip);""",
                3,
            ),
        )
        attr(mat, "ROUGHNESS", 0.36)
    elif key == "M_LabWindow":
        # The existing partition is backed by a solid wall. Keep it opaque and
        # reflective. A weak diffuse fill stands in for adjoining-room light.
        attr(mat, "BASE_COLOR", (0.026, 0.031, 0.043))
        attr(
            mat,
            "EMISSIVE_COLOR",
            custom(
                mat,
                """float a=abs(P.x);
float wash=.16+.23*smoothstep(2.,115.,P.z)+.13*cos(P.x*.017);
return float3(.87,.93,1.)*wash;""",
                3,
            ),
        )
        attr(mat, "METALLIC", 0.17)
        attr(mat, "SPECULAR", 0.68)
        attr(mat, "ROUGHNESS", 0.045)
    elif key == "M_Stainless":
        attr(mat, "BASE_COLOR", (0.57, 0.59, 0.61))
        attr(mat, "METALLIC", 1.0)
        attr(mat, "ROUGHNESS", 0.215)
    elif key in ("M_Glass", "M_LabWaterSurface"):
        water = key == "M_LabWaterSurface"
        put(mat, "blend_mode", u.BlendMode.BLEND_TRANSLUCENT)
        put(mat, "shading_model", u.MaterialShadingModel.MSM_THIN_TRANSLUCENT)
        put(
            mat,
            "translucency_lighting_mode",
            u.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING,
        )
        put(mat, "two_sided", True)
        put(mat, "allow_front_layer_translucency", True)
        put(mat, "screen_space_reflections", True)
        attr(
            mat, "BASE_COLOR", (0.008, 0.011, 0.013) if water else (0.007, 0.008, 0.009)
        )
        attr(mat, "ROUGHNESS", 0.055 if water else 0.040)
        attr(mat, "METALLIC", 0.0)
        attr(mat, "SPECULAR", 0.26 if water else 0.58)
        f = expr(mat, "Fresnel", exponent=5.0, base_reflect_fraction=0.0)
        op = expr(
            mat,
            "LinearInterpolate",
            const_a=0.018 if water else 0.028,
            const_b=0.083 if water else 0.16,
        )
        connect(f, op, "Alpha")
        attr(mat, "OPACITY", op)
        if water:
            attr(
                mat,
                "NORMAL",
                custom(
                    mat,
                    """float2 q=P.xy;
float a=sin(dot(q,float2(.28,.21))+.9*sin(.11*q.y));
float b=cos(dot(q,float2(.091,-.38))+.41*cos(.34*q.x));
float c=cos(dot(q,float2(.41,.35))+.66*sin(.25*q.y));
return normalize(float3(.005*a+.004*b,.005*b+.004*c,1));""",
                    3,
                ),
            )
        thin = expr(mat, "ThinTranslucentMaterialOutput", 0, 980)
        if water:
            trans = value(mat, (0.814, 0.915, 0.992))
        else:
            # Keep section colour in local panel coordinates, including the test rig.
            uv = u.CustomInput()
            put(uv, "input_name", "PanelUV")
            trans = expr(
                mat,
                "Custom",
                inputs=[uv],
                output_type=u.CustomMaterialOutputType.CMOT_FLOAT3,
                code="""float2 d=min(PanelUV.xy,1.-PanelUV.xy);
float edge=min(d.x,d.y);
float3 glass=lerp(float3(.62,.82,.74),float3(.985,.992,.995),smoothstep(.003,.013,edge));
// Pool fill cue for the submerged portion only. Neutral glass outside this lab.
float3 p=LWCToFloat(GetWorldPosition(Parameters));
float wall=1.-smoothstep(2.,4.,min(abs(abs(p.x)-301.),abs(abs(p.y)-151.)));
float wet=wall*smoothstep(0.,12.,-p.z);
float mu=abs(dot(Parameters.CameraVector,Parameters.TangentToWorld[2]));
float depth=wet*min(1.35,.76/max(.15,mu));
return glass*exp(-float3(.105,.047,.009)*depth);""",
            )
            connect(expr(mat, "TextureCoordinate"), trans, "PanelUV")
        connect(trans, thin, "")
    else:
        raise ValueError(key)
    finish(mat, phys)


def materials(keys=TARGETS):
    guard()
    for key in keys:
        if key not in TARGETS:
            raise ValueError(key)
        if key == "M_LabWindow" and not E.does_asset_exist(LAB + key):
            mat = tools.create_asset(key, LAB[:-1], u.Material, u.MaterialFactoryNew())
        else:
            mat = load(LAB + key)
        build(mat, key)
        save(mat)


def studio():
    """Unsaved test world only. First columns are references, remaining spheres are samples."""
    guard()
    w = U.new_blank_map(False)
    if not w or not w.get_path_name().startswith("/Temp/"):
        raise RuntimeError(str(w))

    def ref(name, color, metal, rough):
        m = u.Material(outer=w, name=name)
        attr(m, "BASE_COLOR", color)
        attr(m, "METALLIC", metal)
        attr(m, "ROUGHNESS", rough)
        finish(m)
        return m

    def show(asset, loc, scale, m):
        a = actors.spawn_actor_from_class(u.StaticMeshActor, u.Vector(*loc))
        a.static_mesh_component.set_static_mesh(load("/Engine/BasicShapes/" + asset))
        a.set_actor_scale3d(u.Vector(*scale))
        a.static_mesh_component.set_material(0, m)

    gray = ref("LD_Gray", (0.18,) * 3, 0.0, 0.65)
    chrome = ref("LD_Chrome", (0.92,) * 3, 1.0, 0.045)
    show("Cube", (0.0, 0.0, -5.0), (11.0, 11.0, 0.1), gray)
    show("Cube", (145.0, 0.0, 150.0), (0.1, 11.0, 4.0), gray)
    items = [gray, chrome] + [
        load(LAB + x)
        for x in [
            "M_Galvanized",
            "M_ConcreteClean",
            "M_Room",
            "M_Glass",
            "M_LabWaterSurface",
        ]
    ]
    for i, m in enumerate(items):
        y = (i - 3) * 116.0
        show("Sphere", (0.0, y, 55.0), (1.03,) * 3, m)
        show("Cube", (105.0, y, 163.0), (0.2, 1.03, 0.98), m)
    for y, power in ((-250.0, 14500.0), (300.0, 8000.0)):
        p = u.Vector(-250, y, 335)
        a = actors.spawn_actor_from_class(
            u.RectLight,
            p,
            u.MathLibrary.find_look_at_rotation(p, u.Vector(0.0, 0.0, 70.0)),
        )
        c = a.get_component_by_class(u.RectLightComponent)
        c.set_mobility(u.ComponentMobility.MOVABLE)
        c.set_intensity_units(u.LightUnits.LUMENS)
        c.set_intensity(power)
        c.set_source_width(260.0)
        c.set_source_height(135.0)
    pp = actors.spawn_actor_from_class(u.PostProcessVolume, u.Vector())
    put(pp, "unbound", True)
    s = pp.settings
    for k, v in [
        ("auto_exposure_min_brightness", 4.5),
        ("auto_exposure_max_brightness", 4.5),
        ("auto_exposure_bias", -2.0),
        ("lumen_front_layer_translucency_reflections", True),
    ]:
        put(s, "override_" + k, True)
        put(s, k, v)
    actors.select_nothing()
    k = level.get_active_viewport_config_key()
    level.editor_set_game_view(True, k)
    level.set_level_viewport_fov(68.0, k)
    level.set_level_viewport_camera_info(
        u.Vector(-685, 0, 192), u.Rotator(pitch=-7, yaw=0, roll=0), k
    )
    print(w.get_path_name())


def caustic_material():
    guard()
    name = "M_LabCausticProjection"
    src = load("/UEAcousticBridge/Materials/M_UnderwaterCausticsLF")
    if not E.does_asset_exist(LAB + name):
        m = E.duplicate_asset(
            "/UEAcousticBridge/Materials/M_UnderwaterCausticsLF", LAB + name
        )
        if not m:
            raise RuntimeError("Failed to clone light function")
    m = load(LAB + name)
    node = M.get_material_property_input_node(m, u.MaterialProperty.MP_EMISSIVE_COLOR)
    original = M.get_material_property_input_node(
        src, u.MaterialProperty.MP_EMISSIVE_COLOR
    )
    # Multiply the source function by an inset, feathered rectangular footprint.
    s = original.get_editor_property("code")
    i = s.rindex("return ")
    j = s.index(";", i)
    code = (
        s[:i]
        + """float2 margin=float2(298.,148.)-abs(WorldPos.xy);
float poolMask=smoothstep(0.,16.,min(margin.x,margin.y))*(1.-smoothstep(-9.,-1.,WorldPos.z));
return poolMask*("""
        + s[i + 7 : j]
        + ");"
        + s[j + 1 :]
    )
    put(node, "code", code)
    for x in M.get_material_expressions(m):
        if (
            isinstance(x, u.MaterialExpressionScalarParameter)
            and str(x.get_editor_property("parameter_name")) == "CausticsScale"
        ):
            put(x, "default_value", 0.0205)
    finish(m)
    save(m)


def apply_map(name):
    guard()
    if name not in MAPS or not level.load_level(MAP + name):
        raise RuntimeError(name)
    w = editor.get_editor_world()
    if w.get_path_name().split(".")[0] != MAP + name:
        raise RuntimeError(w.get_path_name())
    windows = 0
    info = []
    for a in actors.get_all_level_actors():
        label = a.get_actor_label()
        if label == "Lab_Window":
            c = a.static_mesh_component
            if c.get_material(0).get_name() not in ["M_Dark", "M_LabWindow"]:
                raise RuntimeError(label)
            c.modify()
            c.set_material(0, load(LAB + "M_LabWindow"))
            windows += 1
        elif label == "Lab_Exposure":
            a.modify()
            s = a.settings
            for field, val in [
                ("lumen_front_layer_translucency_reflections", True),
                ("lumen_reflection_quality", 2.0),
                ("lumen_scene_detail", 1.6),
                ("lumen_scene_lighting_quality", 1.5),
                ("lumen_final_gather_quality", 1.5),
                ("lumen_ambient_occlusion_intensity", 0.78),
                ("color_contrast", u.Vector4(1.055, 1.055, 1.055, 1.0)),
                ("bloom_intensity", 0.19),
                ("vignette_intensity", 0.13),
            ]:
                put(s, "override_" + field, True)
                put(s, field, val)
            put(a, "settings", s)
        elif label in (
            "Lab_Caustics",
            "Lab_CeilingFill",
            "Lab_LED_Realistic",
            "Lab_ReflectionSky",
        ):
            c = a.light_component
            a.modify()
            c.modify()
            if label == "Lab_Caustics":
                c.set_inner_cone_angle(22.0)
                c.set_outer_cone_angle(43.0)
                c.set_light_function_material(load(LAB + "M_LabCausticProjection"))
                c.set_intensity(7600.0)
                c.set_specular_scale(0.0)
                c.set_affect_translucent_lighting(False)
            elif label == "Lab_CeilingFill":
                a.set_actor_location(
                    u.Vector(a.get_actor_location().x, 0.0, 148.0), False, False
                )
                c.set_source_width(440.0)
                c.set_source_height(380.0)
                c.set_cast_shadows(False)
                c.set_intensity(630.0)
                c.set_specular_scale(0.0)
                c.set_affect_translucent_lighting(False)
            elif label == "Lab_LED_Realistic":
                c.set_source_width(220.0)
                c.set_source_height(18.0)
                c.set_intensity(3380.0)
                c.set_specular_scale(1.0)
                c.set_light_color(u.LinearColor(1.0, 0.977, 0.946, 1.0))
            else:
                c.set_intensity(0.77)
            info.append(label)
    if windows != 8:
        raise ValueError(windows)
    for side, y in (("South", -414.0), ("North", 414.0)):
        label = "Lab_WindowFill_" + side
        matches = [
            a for a in actors.get_all_level_actors() if a.get_actor_label() == label
        ]
        if len(matches) > 1:
            raise RuntimeError(label)
        p = u.Vector(0, y, 76.0)
        r = u.MathLibrary.find_look_at_rotation(p, u.Vector(0, 0, 12))
        lamp = (
            matches[0] if matches else actors.spawn_actor_from_class(u.RectLight, p, r)
        )
        lamp.set_actor_label(label)
        c = lamp.light_component
        c.set_mobility(u.ComponentMobility.MOVABLE)
        c.set_intensity_units(u.LightUnits.LUMENS)
        c.set_intensity(2050.0 if y < 0 else 950.0)
        c.set_source_width(925.0)
        c.set_source_height(145.0)
        c.set_attenuation_radius(1450.0)
        c.set_light_color(u.LinearColor(0.80, 0.915, 1.0, 1.0))
        c.set_cast_shadows(False)
        c.set_specular_scale(0.0)
        c.set_affect_translucent_lighting(False)
    if not level.save_current_level():
        raise RuntimeError("Failed to save " + name)
    print("saved", name, windows, info)


def audit(destination):
    """Read back persisted maps. Do not repair a failed check automatically."""
    guard()
    destination = Path(destination)
    destination.mkdir(exist_ok=False, parents=True)
    start = editor.get_editor_world().get_path_name().split(".")[0]
    slots = json.loads((ROOT / "configs/sim2real/lab_bindings.json").read_text())["slots"]
    if sum(s["count"] for s in slots.values()) != 110:
        raise ValueError("slot count")

    def require(ok, what):
        if not ok:
            raise ValueError(str(what))

    checks = {}
    try:
        for name in MAPS:
            require(level.load_level(MAP + name), name)
            require(
                editor.get_editor_world().get_path_name().split(".")[0] == MAP + name,
                name,
            )
            group = {}
            for a in actors.get_all_level_actors():
                group.setdefault(a.get_actor_label(), []).append(a)
            found = {}
            for label, spec in slots.items():
                comps = [
                    c
                    for a in group.get(label, [])
                    for c in a.get_components_by_class(u.StaticMeshComponent)
                ]
                require(len(comps) == spec["count"], (name, label, len(comps)))
                require(
                    all(
                        c.get_material(0) == load(LAB + spec["material"]) for c in comps
                    ),
                    label,
                )
                found[label] = len(comps)
            water = group["water_surface"][0]
            require(
                "AcousticWater" in list(map(str, water.tags))
                and not water.static_mesh_component.cast_shadow,
                "water",
            )
            if "OpticalFixture" in name:
                require(
                    "AcousticIgnore" in list(map(str, group["Lab_RubberMat"][0].tags)),
                    "mat",
                )
                require(
                    "AcousticSem:166" in list(map(str, group["Lab_Bottom"][0].tags)),
                    "backing",
                )
            light = {}
            for label in (
                "Lab_Caustics",
                "Lab_CeilingFill",
                "Lab_LED_Realistic",
                "Lab_WindowFill_North",
                "Lab_WindowFill_South",
            ):
                light[label] = []
                for a in group[label]:
                    c = a.light_component
                    require(
                        c.specular_scale == float(label == "Lab_LED_Realistic"), label
                    )
                    if label != "Lab_LED_Realistic":
                        require(not c.affect_translucent_lighting, label)
                    light[label].append(
                        {
                            "intensity": c.intensity,
                            "specular": c.specular_scale,
                            "translucent": c.affect_translucent_lighting,
                        }
                    )
            c = group["Lab_Caustics"][0].light_component
            require(
                c.get_editor_property("light_function_material")
                == load(LAB + "M_LabCausticProjection"),
                "caustic mask",
            )
            require(c.outer_cone_angle <= 43.0, "cone")
            pp = group["Lab_Exposure"][0].settings.copy()
            require(
                pp.override_lumen_front_layer_translucency_reflections
                and pp.lumen_front_layer_translucency_reflections,
                "front layer",
            )
            checks[name] = {
                "slots": found,
                "lights": light,
                "outer_cone": c.outer_cone_angle,
                "front_layer": True,
            }
            print(name, sum(found.values()), "checked")
            del pp, group, water, c, a, comps
        for key in ("M_LabWaterSurface", "M_Glass"):
            m = load(LAB + key)
            require(
                m.get_editor_property("shading_model")
                == u.MaterialShadingModel.MSM_THIN_TRANSLUCENT,
                key,
            )
            require(
                m.get_editor_property("translucency_lighting_mode")
                == u.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING,
                key,
            )
            require(
                any(
                    isinstance(x, u.MaterialExpressionThinTranslucentMaterialOutput)
                    for x in M.get_material_expressions(m)
                ),
                key,
            )
        for k, pm in [
            ("M_Galvanized", "PM_Steel"),
            ("M_Floor", "PM_Concrete"),
            ("M_Room", "PM_Concrete"),
            ("M_Rubber", "PM_Rubber"),
        ]:
            require(
                load(LAB + k).get_editor_property("phys_material").get_name() == pm, k
            )
        for key in TARGETS:
            m = load(LAB + key)
            require(not M.get_material_error_expressions(m), key)
        (destination / "readback.json").write_text(json.dumps(checks, indent=2))
    finally:
        if not level.load_level(start):
            raise RuntimeError("Could not restore " + start)
    guard()
