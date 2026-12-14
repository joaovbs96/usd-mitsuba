from pxr import Usd

stage = Usd.Stage.Open("scene.xml")
print(stage.GetDefaultPrim().GetPath())  # /Scene
for prim in stage.Traverse():
    print(prim.GetPath(), prim.GetTypeName())
