/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quantized convolution through the TFLite C API and Mesa Teflon. */
#include "tensorflow/lite/c/c_api.h"
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define ELEMENTS 512u

static void require(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "%s\n", message);
        exit(1);
    }
}

static void delegate_error(const char *message)
{
    fprintf(stderr, "Teflon: %s\n", message);
}

static TfLiteInterpreter *interpreter(const TfLiteModel *model,
                                      TfLiteDelegate *delegate)
{
    TfLiteInterpreterOptions *options = TfLiteInterpreterOptionsCreate();
    require(options, "create interpreter options");
    TfLiteInterpreterOptionsSetNumThreads(options, 1);
    if (delegate) {
        TfLiteInterpreterOptionsAddDelegate(options, delegate);
    }
    TfLiteInterpreter *instance = TfLiteInterpreterCreate(model, options);
    TfLiteInterpreterOptionsDelete(options);
    require(instance, "create interpreter");
    require(TfLiteInterpreterAllocateTensors(instance) == kTfLiteOk,
            "allocate tensors");
    require(TfLiteInterpreterGetInputTensorCount(instance) == 1 &&
            TfLiteInterpreterGetOutputTensorCount(instance) == 1,
            "expected one input and one output");
    const TfLiteTensor *input = TfLiteInterpreterGetInputTensor(instance, 0);
    const TfLiteTensor *output = TfLiteInterpreterGetOutputTensor(instance, 0);
    require(TfLiteTensorType(input) == kTfLiteUInt8 &&
            TfLiteTensorType(output) == kTfLiteUInt8 &&
            TfLiteTensorByteSize(input) == ELEMENTS &&
            TfLiteTensorByteSize(output) == ELEMENTS,
            "use the accompanying teflon-conv.tflite model");
    return instance;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: %s MODEL LIBTEFLON OUTPUT_DIRECTORY\n",
                argv[0]);
        return 2;
    }
    TfLiteModel *model = TfLiteModelCreateFromFile(argv[1]);
    require(model, "load TFLite model");
    void *library = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        fprintf(stderr, "%s\n", dlerror());
        return 1;
    }
    TfLiteDelegate *(*create_delegate)(char **, char **, size_t,
                                      void (*)(const char *));
    void (*destroy_delegate)(TfLiteDelegate *);
    create_delegate = dlsym(library, "tflite_plugin_create_delegate");
    destroy_delegate = dlsym(library, "tflite_plugin_destroy_delegate");
    require(create_delegate && destroy_delegate, "load delegate entry points");
    TfLiteDelegate *delegate = create_delegate(NULL, NULL, 0, delegate_error);
    require(delegate, "create Teflon delegate");
    TfLiteInterpreter *cpu = interpreter(model, NULL);
    TfLiteInterpreter *npu = interpreter(model, delegate);

    char path[4096];
    int length = snprintf(path, sizeof(path), "%s/checks.json", argv[3]);
    require(length >= 0 && (size_t)length < sizeof(path),
            "output path too long");
    FILE *checks = fopen(path, "wx");
    require(checks, "create checks.json");
    fprintf(checks, "{\"version\":1,\"checks\":[");
    unsigned mismatches = 0;
    for (unsigned iteration = 0; iteration < 3; iteration++) {
        uint8_t input[ELEMENTS], expected[ELEMENTS], actual[ELEMENTS];
        for (unsigned i = 0; i < ELEMENTS; i++) {
            input[i] = 112 + 2 * ((i + iteration * 3) % 16);
        }
        TfLiteInterpreter *instances[] = {cpu, npu};
        uint8_t *outputs[] = {expected, actual};
        for (unsigned i = 0; i < 2; i++) {
            require(TfLiteTensorCopyFromBuffer(
                        TfLiteInterpreterGetInputTensor(instances[i], 0),
                        input, sizeof(input)) == kTfLiteOk, "copy input");
            require(TfLiteInterpreterInvoke(instances[i]) == kTfLiteOk,
                    "invoke interpreter");
            require(TfLiteTensorCopyToBuffer(
                        TfLiteInterpreterGetOutputTensor(instances[i], 0),
                        outputs[i], ELEMENTS) == kTfLiteOk, "copy output");
        }
        unsigned errors = 0;
        for (unsigned i = 0; i < ELEMENTS; i++) {
            errors += actual[i] != expected[i];
        }
        mismatches += errors;
        printf("submit=%u elements=%u mismatches=%u\n",
               iteration + 1, ELEMENTS, errors);
        fprintf(checks,
                "%s{\"submit\":%u,\"job\":0,\"output\":0,"
                "\"spans\":[[0,%u]],\"compare\":{\"type\":\"bytes\"}}",
                iteration ? "," : "", iteration + 1, ELEMENTS);
    }
    fprintf(checks, "]}\n");
    require(!fclose(checks), "write checks.json");
    TfLiteInterpreterDelete(npu);
    TfLiteInterpreterDelete(cpu);
    destroy_delegate(delegate);
    TfLiteModelDelete(model);
    dlclose(library);
    return mismatches ? 1 : 0;
}
