// Surfaces the material tests run over: one per DAZ shader family and surface kind, with the
// channels real content uses. Values are typical rather than taken from any product.

import { channels } from './describe'

export const CASES: { name: string; ch: ReturnType<typeof channels> }[] = [
  {
    // Iray Uber skin as the fixture figure has it
    name: 'Body',
    ch: channels([
      ['diffuse', [1, 1, 1], '/Runtime/Textures/Test/BoxSkin_D.png'],
      ['Translucency Weight', 0.5],
      ['Translucency Color', [0.9, 0.35, 0.25]],
      ['Glossy Roughness', 0.45],
    ]),
  },
  {
    // a Genesis 8 face: dual lobe, glossy layer, bump and normal maps, translucency map, SSS tint
    name: 'Face',
    ch: channels([
      ['Base Color', [1, 1, 1], '/T/FaceD.jpg'],
      ['Translucency Weight', 0.75],
      ['Translucency Color', [0.85, 0.6, 0.5], '/T/FaceSSS.jpg'],
      ['SSS Reflectance Tint', [1, 0.9, 0.85]],
      ['Transmitted Color', [0.6, 0.3, 0.2]],
      ['Transmitted Measurement Distance', 0.5],
      ['SSS Mode', 1],
      ['SSS Color', [0.9, 0.6, 0.5]],
      ['Scattering Measurement Distance', 0.15],
      ['SSS Direction', 0.25],
      ['Glossy Layered Weight', 1],
      ['Glossy Reflectivity', 0.5],
      ['Glossy Roughness', 0.6, '/T/FaceS.jpg'],
      ['Dual Lobe Specular Weight', 0.25],
      ['Dual Lobe Specular Reflectivity', 0.5],
      ['Specular Lobe 1 Roughness', 0.85],
      ['Specular Lobe 2 Roughness', 0.3],
      ['Dual Lobe Specular Ratio', 0.85],
      ['Normal Map', 1, '/T/FaceNM.jpg'],
      ['Bump Strength', 1.2, '/T/FaceB.jpg'],
      ['Metallic Weight', 0],
    ]),
  },
  {
    // dual lobe only, no glossy layer: the main lobe is the broad dual lobe
    name: 'Torso',
    ch: channels([
      ['Base Color', [1, 1, 1], '/T/TorsoD.jpg'],
      ['Translucency Weight', 0.6],
      ['Translucency Color', [0.9, 0.7, 0.6]],
      ['Glossy Layered Weight', 0],
      ['Glossy Roughness', 0.5, '/T/TorsoS.jpg'],
      ['Dual Lobe Specular Weight', 0.3],
      ['Dual Lobe Specular Reflectivity', 0.4],
      ['Specular Lobe 1 Roughness', 0.7],
      ['Specular Lobe 2 Roughness', 0.25],
      ['Dual Lobe Specular Ratio', 0.8],
      ['Bump Strength', 1, '/T/TorsoB.jpg'],
    ]),
  },
  {
    // refractive eye shell
    name: 'Cornea',
    ch: channels([
      ['Base Color', [1, 1, 1]],
      ['Glossy Roughness', 0.05],
      ['Refraction Weight', 1],
      ['Refraction Index', 1.376],
      ['Translucency Weight', 0],
    ]),
  },
  {
    // cutout hair with a top coat
    name: 'Hair',
    ch: channels([
      ['Base Color', [0.3, 0.2, 0.1], '/T/HairD.jpg'],
      ['Cutout Opacity', 1, '/T/HairA.jpg'],
      ['Glossy Roughness', 0.4],
      ['Top Coat Weight', 0.5],
      ['Top Coat Roughness', 0.2],
      ['Translucency Weight', 0.3],
    ]),
  },
  {
    // translucent cloth that is not skin by name
    name: 'Shirt',
    ch: channels([
      ['Base Color', [0.8, 0.8, 0.9], '/T/ShirtD.jpg'],
      ['Translucency Weight', 0.3],
      ['Translucency Color', [1, 1, 1]],
      ['Glossy Roughness', 0.7],
      ['Metallic Weight', 0.1, '/T/ShirtM.jpg'],
    ]),
  },
  {
    // a light panel: emission with a luminance in physical units
    name: 'Panel',
    ch: channels([
      ['Base Color', [0.2, 0.2, 0.2]],
      ['Emission Color', [1, 0.95, 0.9], '/T/PanelE.jpg'],
      ['Emission Temperature', 4500],
      ['Luminance', 1500],
      ['Luminance Units', 0],
      ['Two Sided Light', true],
      ['Glossy Roughness', 0.5],
    ]),
  },
  {
    // an old 3Delight material: top-level channels only
    name: 'Legs',
    ch: channels([
      ['diffuse', [0.9, 0.8, 0.7], '/T/LegsD.jpg'],
      ['transparency', 1],
      ['bump', 0.5, '/T/LegsB.jpg'],
      ['glossiness', 0.3],
    ]),
  },
  {
    // Genesis 8.1 PBRSkin with detail (normal map mode) and makeup
    name: 'Face PBR',
    ch: channels([
      ['Diffuse Enable', true],
      ['Base Color', [1, 1, 1], '/T/F81D.jpg'],
      ['Translucency Enable', true],
      ['Translucency Weight', 0.5],
      ['Translucency Color', [0.9, 0.6, 0.5], '/T/F81T.jpg'],
      ['Bump Enable', true],
      ['Normal Map', 1, '/T/F81NM.jpg'],
      ['Bump Strength', 1, '/T/F81B.jpg'],
      ['Dual Lobe Specular Enable', true],
      ['Dual Lobe Specular Weight', 0.6],
      ['Dual Lobe Specular Reflectivity', 0.5],
      ['Specular Lobe 1 Roughness', 0.5, '/T/F81S.jpg'],
      ['Specular Lobe 2 Roughness Mult', 0.4],
      ['Dual Lobe Specular Roughness Mult', 1],
      ['Dual Lobe Specular Ratio', 0.15],
      ['Detail Enable', true],
      ['Detail Weight', 1, '/T/F81DW.jpg'],
      ['Detail Normal Map', 1, '/T/Detail_NM.png'],
      ['Detail Normal Map Mode', 1],
      ['Detail Horizontal Tiles', 20],
      ['Detail Vertical Tiles', 20],
      ['Detail Horizontal Offset', 0],
      ['Detail Vertical Offset', 0],
      ['Detail Specular Roughness Mult', 0.8],
      ['Makeup Enable', true],
      ['Makeup Weight', 1, '/T/F81MW.jpg'],
      ['Makeup Base Color', [1, 1, 1], '/T/F81MC.jpg'],
      ['Makeup Roughness Mult', 1],
    ]),
  },
  {
    // PBRSkin face with the volume switches on: transmission and measured subsurface
    name: 'Head PBR',
    ch: channels([
      ['Diffuse Enable', true],
      ['Base Color', [1, 1, 1], '/T/HeadD.jpg'],
      ['Translucency Enable', true],
      ['Transmission Enable', true],
      ['Translucency Weight', 0.6],
      ['Translucency Color', [0.85, 0.55, 0.45], '/T/HeadT.jpg'],
      ['SSS Reflectance Tint', [1, 0.92, 0.88]],
      ['Sub Surface Enable', true],
      ['Transmitted Color', [0.7, 0.4, 0.3]],
      ['Transmitted Measurement Distance', 0.4],
      ['SSS Color', [0.8, 0.5, 0.4]],
      ['Scattering Measurement Distance', 0.2],
      ['SSS Direction', 0.2],
      ['Glossy Roughness', 0.45],
      ['Dual Lobe Specular Enable', true],
      ['Dual Lobe Specular Weight', 0.5],
      ['Dual Lobe Specular Reflectivity', 0.5],
      ['Specular Lobe 1 Roughness', 0.55],
      ['Specular Lobe 2 Roughness Mult', 0.35],
      ['Dual Lobe Specular Ratio', 0.2],
    ]),
  },
  {
    name: 'Fingernails',
    ch: channels([
      ['Base Color', [0.92, 0.88, 0.84]],
      ['Glossy Roughness', 0.15],
      ['Translucency Weight', 0.4],
      ['Translucency Color', [1, 0.95, 0.9]],
    ]),
  },
  {
    name: 'Teeth',
    ch: channels([
      ['Base Color', [0.95, 0.95, 0.92]],
      ['Glossy Roughness', 0.2],
      ['Translucency Weight', 0.25],
      ['Translucency Color', [1, 1, 0.95]],
    ]),
  },
  {
    // a tear with translucency must stay glass
    name: 'Eye Moisture',
    ch: channels([
      ['Base Color', [1, 1, 1]],
      ['Glossy Roughness', 0.02],
      ['Refraction Weight', 1],
      ['Refraction Index', 1.336],
      ['Translucency Weight', 0.3],
      ['Translucency Color', [1, 1, 1]],
    ]),
  },
  {
    // both maps present: the path tracer bakes them into one tangent normal
    name: 'Forearm',
    ch: channels([
      ['Base Color', [1, 1, 1], '/T/ArmD.jpg'],
      ['Normal Map', 1, '/T/ArmNM.jpg'],
      ['Bump Strength', 0.6, '/T/ArmB.jpg'],
      ['Glossy Roughness', 0.4],
      ['Translucency Weight', 0.5],
      ['Translucency Color', [0.9, 0.6, 0.5]],
    ]),
  },
  {
    // PBRSkin with its layers switched off and a height-map detail
    name: 'Torso PBR',
    ch: channels([
      ['Diffuse Enable', true],
      ['Base Color', [1, 1, 1], '/T/T81D.jpg'],
      ['Translucency Enable', false],
      ['Translucency Weight', 0.5],
      ['Bump Enable', true],
      ['Bump Strength', 1, '/T/T81B.jpg'],
      ['Dual Lobe Specular Enable', false],
      ['Dual Lobe Specular Weight', 0.6],
      ['Specular Lobe 1 Roughness', 0.5],
      ['Specular Lobe 2 Roughness Mult', 0.4],
      ['Detail Enable', true],
      ['Detail Weight', 0.5],
      ['Detail Normal Map', 1, '/T/Detail_H.png'],
      ['Detail Normal Map Mode', 0],
      ['Detail Horizontal Tiles', 12],
      ['Detail Vertical Tiles', 12],
      ['Makeup Enable', false],
      ['Makeup Weight', 1],
    ]),
  },
]
