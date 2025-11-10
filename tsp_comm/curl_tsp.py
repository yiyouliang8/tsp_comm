import requests

url='https://qa-adcu.roxmotor.com/g/28643313/api/noa/config/get'
#url = "https://qa-mp.roxmotor.com/g/28643313//api/noa/config/get"
params = {
    "configType": 3,
    "fileVersion": 0
}
headers = {
    "vin": "ROXTEST0123456786",
    "sn": "111111",
    "timestamp": "1760925969737",
    "nonce": "5441377514836698",
    "skip-auth": "true",
    "skip-sign": "true",
    "skip-Request-Expired": "true",
    "x-timezone": "Asia/Shanghai",
    "language": "zh"
}

response = requests.get(url, params=params, headers=headers)
print(response.text)
