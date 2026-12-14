from pxr import Sdf, Usd

# Arguments in the path: the source is Z up and in centimetres.
stage = Usd.Stage.Open(
    "scene.xml:SDF_FORMAT_ARGS:mitsubaSourceUpAxis=Z&mitsubaSourceMetersPerUnit=0.01")

# Arguments as a dictionary: refuse the file if an element is unsupported or invalid.
layer = Sdf.Layer.FindOrOpen("scene.xml", {"invalidValues": "refuse"})
print(layer is not None)
