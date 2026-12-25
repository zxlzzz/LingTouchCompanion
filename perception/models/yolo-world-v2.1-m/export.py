from ultralytics import YOLOWorld
model=YOLOWorld("yolov8m-worldv2.pt")
model.set_classes("keys,remote control,laptop,headphones,phone charger,backpack,desk lamp,pair of glasses,kettle,electrical outlet,air conditioner remote control,printer,computer monitor,keyboard".split(","))
print(model.names)
model.export(format="onnx",imgsz=640,opset=13,simplify=False)
