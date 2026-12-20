#include "startup_signature.h"

#include "a11y_policy.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>

namespace island::startup {
namespace {

// Exact verbatim 7 <path> outlines from docs/brand/dotisle-wordmark.svg (viewBox="-20 -16 368 197.8876")
constexpr std::array<std::string_view, kWordmarkPathCount> kVerbatimPaths = {
    "M53.4004 0 C58.4575 0 64.245 0.6743 70.763 2.0228 C76.1573 3.1466 82.001 5.2257 88.2943 8.2599 C93.0142 10.6199 "
    "98.0151 13.9913 103.2969 18.3741 C107.2302 21.6331 110.9388 26.0159 114.4225 31.5225 C117.1196 35.6805 119.3672 "
    "40.7938 121.1653 46.8623 C122.4015 51.4699 123.0196 56.8079 123.0196 62.8764 C122.9072 67.2592 122.0643 72.3163 "
    "120.491 78.0476 C119.3672 82.3181 117.4568 86.9818 114.7597 92.0389 C112.6245 95.9722 109.5902 100.1864 105.6569 "
    "104.6816 C102.6227 108.053 98.6332 111.593 93.6885 115.3015 C90.0923 117.9986 85.4848 120.7519 79.8658 123.5614 "
    "C75.7077 125.5842 70.7069 127.5509 64.8631 129.4613 C60.5927 130.8099 55.367 132.0461 49.1862 133.1699 C44.9157 "
    "133.9565 39.971 134.5746 34.352 135.0241 C30.6435 135.2489 26.3731 135.4174 21.5408 135.5298 C19.5179 135.5298 "
    "17.1018 135.5298 14.2923 135.5298 C12.4942 135.5298 11.2299 134.8275 10.4995 133.4227 C9.769 132.018 9.769 "
    "130.6413 10.4995 129.2928 C11.2299 127.9442 12.4942 127.2699 14.2923 127.2699 C16.9894 127.3823 19.2932 127.3823 "
    "21.2036 127.2699 C21.4284 126.9328 21.8217 126.1461 22.3836 124.91 C24.0693 120.9767 25.9236 116.4815 27.9464 "
    "111.4244 C31.6549 102.6588 34.0711 96.8712 35.1949 94.0617 C39.1282 84.3971 41.6567 78.16 42.7805 75.3505 "
    "C43.6796 73.1029 46.0395 67.203 49.8604 57.6507 C51.9956 52.3689 53.7937 47.7613 55.2547 43.8281 C56.7156 "
    "40.1195 57.7832 37.3662 58.4575 35.5682 C58.4575 35.1186 59.0194 33.4329 59.4689 32.5339 C60.0308 30.8482 "
    "61.0984 29.893 62.6717 29.6682 C64.245 29.4435 65.5374 29.9211 66.5488 31.1011 C67.5602 32.281 67.7288 33.7139 "
    "67.0545 35.3996 C66.8298 36.0739 66.2679 37.591 66.0431 38.2653 C65.4812 40.0633 64.4698 42.8728 63.0088 46.6937 "
    "C61.4355 50.7394 59.5813 55.4032 57.4461 60.685 C53.5128 70.3496 51.1528 76.2496 50.3661 78.3848 C49.2423 "
    "81.1943 46.7138 87.4875 42.7805 97.2646 C41.6567 99.9617 39.2406 105.693 35.532 114.4586 C33.734 118.9538 "
    "31.9921 123.1119 30.3064 126.9328 C31.4302 126.9328 32.554 126.8766 33.6778 126.7642 C38.9596 126.3147 43.6234 "
    "125.7528 47.669 125.0785 C53.5128 124.0671 58.4013 122.9433 62.3346 121.7071 C67.7288 119.9091 72.3364 118.0548 "
    "76.1573 116.1443 C81.3267 113.5596 85.541 111.0873 88.8 108.7273 C93.1828 105.3559 96.7789 102.2093 99.5884 "
    "99.2874 C102.9598 95.3541 105.6007 91.6456 107.5112 88.1618 C109.8712 83.6666 111.613 79.621 112.7368 76.0248 "
    "C114.0854 70.9677 114.7597 66.5849 114.7597 62.8764 C114.872 57.7069 114.3663 53.1556 113.2425 49.2223 C111.6692 "
    "43.9404 109.815 39.5014 107.6797 35.9053 C104.6455 31.1853 101.4427 27.4206 98.0713 24.6111 C93.4637 20.6779 "
    "89.0809 17.6998 84.9229 15.677 C79.1915 12.9798 73.9097 11.0694 69.0773 9.9456 C62.7841 8.7094 57.2775 8.0913 "
    "52.5575 8.0913 C46.3767 8.3161 41.2072 9.1027 37.0492 10.4513 C31.6549 12.137 27.2721 14.1598 23.9007 16.5198 "
    "C19.7427 19.5541 16.5399 22.6445 14.2923 25.7911 C11.5952 29.7244 9.7971 33.3206 8.8981 36.5796 C8.1114 40.1757 "
    "7.8866 43.2662 8.2238 45.8509 C8.7857 48.6604 9.5161 50.9642 10.4152 52.7622 C11.4266 54.3355 12.438 55.6841 "
    "13.4494 56.8079 L13.4494 56.9765 C13.899 57.426 14.1237 57.6507 14.1237 57.6507 C15.697 58.5498 16.4837 59.7579 "
    "16.4837 61.275 C16.4837 62.7921 15.8656 64.0002 14.6294 64.8992 C13.3932 65.7983 11.9323 65.7983 10.2466 64.8992 "
    "C9.46 64.4497 8.4485 63.6069 7.2124 62.3707 C5.9762 60.9098 4.6838 59.0555 3.3353 56.8079 C1.9867 54.3355 0.9753 "
    "51.1327 0.301 47.1994 C-0.2609 43.7157 -0.0361 39.5576 0.9753 34.7253 C1.9867 30.5673 4.1781 26.0721 7.5495 "
    "21.2397 C10.2466 17.4188 14.0675 13.6541 19.0122 9.9456 C22.9455 7.1361 28.115 4.6638 34.5206 2.5285 C39.3529 "
    "1.0676 45.2529 0.2248 52.2204 0 C52.6699 0 53.0633 0 53.4004 0 Z",

    "M131.7852 96.0846 C132.0099 96.3093 132.7966 96.7589 132.7966 96.7589 C132.0099 97.096 130.9423 97.7141 129.5938 "
    "98.6131 C128.0205 99.9617 126.2224 102.0969 124.1996 105.0188 C122.2891 107.8282 120.772 110.8063 119.6482 "
    "113.9529 C118.8615 116.5377 118.693 118.3919 119.1425 119.5157 C119.3672 119.7405 119.8729 119.8529 120.6596 "
    "119.8529 C122.1205 119.6281 123.9186 118.7853 126.0538 117.3243 C128.0766 115.751 130.0433 113.5596 131.9537 "
    "110.7501 C133.1899 108.7273 133.9204 106.5359 134.1451 104.1759 C134.2575 102.715 133.9204 101.1417 133.1337 "
    "99.456 C132.5718 98.2198 131.7852 97.2084 130.7738 96.4217 L130.7738 96.2531 C130.9985 96.2531 131.2233 96.197 "
    "131.448 96.0846 C131.5604 96.0846 131.6166 96.0846 131.6166 96.0846 L131.7852 95.916 C131.7852 95.8036 131.8976 "
    "95.916 132.1223 96.2531 C132.6842 97.0398 133.5833 97.8265 134.8194 98.6131 C136.0556 99.2874 137.7975 99.6807 "
    "140.0451 99.7931 C143.7656 99.7931 149.305 98.3849 157.7449 95.7474 C159.9925 95.0732 161.9591 94.4551 163.6448 "
    "93.8932 C165.3305 93.2189 166.7633 93.4156 167.9433 94.4832 C169.1233 95.5508 169.5728 96.8431 169.2919 98.3603 "
    "C169.0109 99.8774 168.0276 100.9731 166.3419 101.6474 C164.5438 102.2093 162.521 102.8274 160.2734 103.5016 "
    "C156.4525 104.7378 153.1935 105.693 150.4964 106.3673 C146.0012 107.4911 142.3489 107.9968 139.5394 107.8844 "
    "C135.7185 107.6597 132.6842 106.873 130.4366 105.5245 C127.8519 103.8388 125.9976 102.0407 124.8738 100.1302 "
    "C123.6377 97.4331 123.4129 95.017 124.1996 92.8818 C125.211 90.4094 126.8967 88.8361 129.2566 88.1618 C130.1557 "
    "88.0494 130.6052 87.9932 130.6052 87.9932 C132.5156 87.9932 134.4261 88.7237 136.3366 90.1846 C138.247 91.9827 "
    "139.7079 94.0056 140.7194 96.2531 C142.0679 99.3998 142.5736 102.3778 142.2365 105.1873 C141.787 109.0082 "
    "140.607 112.3796 138.6965 115.3015 C136.2242 119.01 133.5271 121.9319 130.6052 124.0671 C126.7843 126.6518 "
    "123.2443 127.9442 119.9853 127.9442 C118.7491 127.8318 118.1311 127.7756 118.1311 127.7756 C114.872 126.989 "
    "112.6245 124.9661 111.3883 121.7071 C111.0511 120.5833 110.8826 120.0214 110.8826 120.0214 C110.433 117.5491 "
    "110.8264 114.571 112.0626 111.0873 C113.5235 107.154 115.3216 103.5578 117.4568 100.2988 C120.0415 96.7027 "
    "122.4577 94.0056 124.7053 92.2075 C127.4024 90.1846 129.7623 89.0047 131.7852 88.6675 C134.0328 88.4428 135.8308 "
    "88.8923 137.1794 90.0161 C138.528 91.1399 139.0337 92.4884 138.6965 94.0617 C138.3594 95.6351 137.5165 96.6465 "
    "136.168 97.096 C134.8194 97.5455 133.3585 97.2084 131.7852 96.0846 Z",

    "M204.27 9.4399 C205.731 9.4399 206.8829 10.058 207.7257 11.2942 C208.5686 12.5303 208.5405 13.9913 207.6414 "
    "15.677 C207.3043 16.3512 206.63 17.6998 205.6186 19.7226 C204.0453 22.8693 202.0786 27.0273 199.7187 32.1968 "
    "C197.9206 36.3548 195.3359 42.4795 191.9645 50.5708 C194.8863 50.4585 199.1006 50.2899 204.6072 50.0651 "
    "C207.1919 49.9527 210.9285 49.7842 215.817 49.5594 C220.7056 49.3347 224.1612 49.1661 226.1841 49.0537 C228.8812 "
    "48.9413 232.7302 48.7728 237.7311 48.548 C242.732 48.3232 245.7943 48.1547 246.9181 48.0423 C252.5371 47.8175 "
    "256.3018 47.649 258.2123 47.5366 C260.0103 47.5366 261.3308 48.2109 262.1736 49.5594 C263.0165 50.908 263.0727 "
    "52.2565 262.3422 53.6051 C261.6117 54.9536 260.3475 55.6841 258.5494 55.7965 C256.7513 55.9089 252.9866 56.0774 "
    "247.2552 56.3022 C246.0191 56.3022 242.9286 56.4427 237.9839 56.7236 C233.0392 57.0046 229.2183 57.2012 226.5212 "
    "57.3136 C224.4984 57.3136 221.0427 57.426 216.1542 57.6507 C211.2657 57.8755 207.529 58.0441 204.9443 58.1565 "
    "C197.752 58.606 192.2454 58.8869 188.4245 58.9993 C186.5141 63.6069 183.7608 70.2373 180.1646 78.8905 C176.5685 "
    "87.6561 173.2533 95.9722 170.219 103.8388 C169.0952 106.6483 166.3419 113.5596 161.9591 124.5728 C161.2848 "
    "126.4833 159.3182 131.4842 156.0592 139.5755 C155.6097 140.8117 155.1039 142.0478 154.5421 143.284 C153.8678 "
    "144.9697 152.7721 145.9249 151.2549 146.1497 C149.7378 146.3745 148.4736 145.8688 147.4621 144.6326 C146.4507 "
    "143.3964 146.2821 141.9355 146.9564 140.2498 C147.4059 139.126 147.9117 137.8898 148.4736 136.5412 C151.7326 "
    "128.4499 153.6992 123.449 154.3735 121.5386 C158.7563 110.413 161.4534 103.5016 162.4648 100.8045 C165.6114 "
    "92.8256 168.9828 84.5095 172.579 75.8562 C175.3885 69.0011 177.6361 63.4945 179.3218 59.3364 C176.737 59.4488 "
    "174.4332 59.5612 172.4104 59.6736 C167.3533 60.0107 164.4315 60.1793 163.6448 60.1793 C161.9591 60.1793 160.6667 "
    "60.1793 159.7677 60.1793 C157.9696 59.9545 156.7615 59.1398 156.1435 57.735 C155.5254 56.3303 155.6378 54.9817 "
    "156.4806 53.6894 C157.3234 52.397 158.7001 51.807 160.6106 51.9194 C161.1724 52.0318 162.1277 52.088 163.4762 "
    "52.088 C164.2629 51.9756 167.0724 51.807 171.9047 51.5822 C174.6018 51.3575 178.2542 51.1889 182.8617 51.0765 "
    "C183.0865 50.8518 183.1427 50.1213 183.3674 49.8966 C187.5255 40.0071 190.5035 32.9834 192.3016 28.8254 C194.6616 "
    "23.4312 196.6844 19.1607 198.3701 16.0141 C199.3815 13.8789 200.112 12.4741 200.5615 11.7999 C201.4605 10.2265 "
    "202.6967 9.4399 204.27 9.4399 Z",

    "M195.8416 93.2189 C195.6168 93.6684 195.3359 94.3989 194.9987 95.4103 C194.2121 97.2084 193.4254 99.2312 192.6387 "
    "101.4788 C192.1892 102.4902 191.5992 103.9792 190.8688 105.9459 C190.1383 107.9125 189.6607 109.2892 189.4359 "
    "110.0758 C189.0988 110.8625 188.6212 112.0706 188.0031 113.7001 C187.385 115.3296 186.9074 116.5939 186.5702 "
    "117.4929 C186.3455 117.9424 185.615 119.8529 184.3788 123.2243 C183.9293 124.2357 183.3112 125.6966 182.5246 "
    "127.6071 C182.2998 128.169 181.7941 129.2928 181.0075 130.9785 C179.9164 133.8878 178.3929 135.6954 176.0347 "
    "135.6141 C174.4051 135.5579 173.2533 134.8836 172.579 133.5913 C171.9047 132.2989 171.9609 130.8099 172.7475 "
    "129.1242 C172.9723 128.8994 173.2533 128.3937 173.5904 127.6071 C174.2647 126.0337 174.7704 124.9661 175.1075 "
    "124.4042 C175.7818 122.6062 176.3437 121.2014 176.7932 120.19 C177.6923 117.7177 178.4227 115.8072 178.9846 "
    "114.4586 C179.2094 113.672 179.6589 112.4639 180.3332 110.8344 C181.0075 109.2049 181.457 107.9406 181.6817 "
    "107.0416 C182.0189 106.2549 182.5527 104.9064 183.2831 102.9959 C184.0136 101.0855 184.5474 99.6245 184.8845 "
    "98.6131 C185.7836 96.2531 186.5702 94.1741 187.2445 92.3761 C187.8064 91.0275 188.1997 90.1285 188.4245 89.6789 "
    "C189.3235 87.9932 190.5316 87.1223 192.0488 87.0661 C193.5659 87.0099 194.774 87.628 195.673 88.9204 C196.572 "
    "90.2127 196.6282 91.6456 195.8416 93.2189 Z M204.27 71.4734 C204.27 71.6982 203.8205 72.822 203.5958 73.4963 "
    "C203.371 74.2829 203.09 75.0696 202.7529 75.8562 C202.6405 76.1934 202.472 76.6429 202.2472 77.2048 C201.5729 "
    "78.8905 200.4772 79.8457 198.9601 80.0705 C197.443 80.2952 196.1787 79.8176 195.1673 78.6376 C194.1559 77.4577 "
    "193.9873 76.0248 194.6616 74.3391 C194.8863 73.6648 194.9987 73.2153 194.9987 72.9906 C195.2235 72.4287 195.5044 "
    "71.6982 195.8416 70.7992 C195.9539 70.2373 196.1787 69.6192 196.5158 68.9449 C197.0777 67.2592 198.1172 66.2759 "
    "199.6344 65.9949 C201.1515 65.714 202.4439 66.1354 203.5115 67.2592 C204.5791 68.383 204.8319 69.7877 204.27 "
    "71.4734 Z",

    "M224.3298 100.1302 C226.4212 98.4571 228.8812 95.1122 228.8812 92.0389 C228.8812 90.9151 227.4764 89.5104 "
    "226.3526 89.5104 C225.3412 89.6228 223.9365 90.1285 222.1384 91.0275 C220.1156 92.1513 217.9242 93.8932 215.5642 "
    "96.2531 C213.7661 98.0512 212.249 100.2426 211.0128 102.8274 C210.1138 104.6254 209.8328 106.7606 210.17 109.233 "
    "C210.5071 111.0311 211.5185 113.4472 213.2042 116.4815 C213.6537 117.2681 214.4966 118.701 215.7328 120.78 "
    "C216.9689 122.859 217.9242 124.4604 218.5984 125.5842 C220.3965 128.7309 221.8013 132.1584 222.8127 135.867 "
    "C223.4869 139.126 223.4308 142.3288 222.6441 145.4754 C222.6441 145.4754 222.4755 146.1497 222.1384 147.4983 "
    "C220.9022 150.982 218.5422 154.4658 215.0585 157.9496 C212.3614 160.4219 208.8776 162.5571 204.6072 164.3552 "
    "C201.4605 165.479 198.5949 165.9847 196.0101 165.8723 C195.7854 165.8723 195.4482 165.7038 194.9987 165.7038 "
    "C194.774 165.7038 194.6054 165.7038 194.493 165.7038 C191.6835 165.1419 189.7731 163.8495 188.7616 161.8267 "
    "C188.3121 161.04 187.975 159.7476 187.7502 157.9496 C187.975 155.2525 189.3235 151.6563 191.7959 147.1611 "
    "C193.8187 143.6773 196.6844 139.6879 200.3929 135.1927 C203.3148 131.5965 207.3043 127.4947 212.3614 122.8871 "
    "C215.8451 119.7405 220.2841 116.1443 225.6784 112.0987 C228.825 109.8511 232.9268 107.0978 237.9839 103.8388 "
    "C239.3325 102.9397 242.4791 100.9169 247.4238 97.7703 C247.8733 97.5455 248.4914 97.1803 249.2781 96.6746 "
    "C250.0647 96.1689 250.6266 95.8036 250.9638 95.5789 C252.5371 94.5675 254.0261 94.4551 255.4309 95.2417 "
    "C256.8356 96.0284 257.538 97.1522 257.538 98.6131 C257.538 100.0741 256.8075 101.3664 255.3466 102.4902 "
    "C255.0094 102.715 254.4475 103.0802 253.6609 103.5859 C252.8742 104.0916 252.2561 104.4569 251.8066 104.6816 "
    "C246.8619 107.8282 243.7715 109.7949 242.5353 110.5815 C237.5906 113.8406 233.6011 116.5377 230.5669 118.6729 "
    "C225.3974 122.6062 221.1832 126.0337 217.9242 128.9556 C213.2042 133.226 209.4395 137.047 206.63 140.4183 "
    "C203.371 144.464 200.7863 148.0602 198.8758 151.2068 C197.3025 154.0163 196.3473 156.1515 196.0101 157.6124 "
    "L195.8416 157.781 C195.8416 157.5562 195.5606 157.5 195.3359 157.2753 C195.2235 157.2753 195.1673 157.2753 "
    "195.1673 157.2753 C195.1673 157.3877 195.1673 157.4439 195.1673 157.4439 C195.1673 157.4439 195.2797 157.5 "
    "195.5044 157.6124 C197.1901 157.8372 199.1568 157.5562 201.4044 156.7696 C204.551 155.5334 207.1919 153.9601 "
    "209.3271 152.0496 C211.7995 149.6897 213.429 147.3859 214.2156 145.1383 C215.1147 142.3288 215.3394 139.9126 "
    "214.8899 137.8898 C214.2156 135.0803 213.0918 132.327 211.5185 129.6299 C210.8442 128.5061 209.889 126.9328 "
    "208.6528 124.91 C207.4167 122.8871 206.5176 121.4262 205.9557 120.5271 C203.7081 116.3691 202.4158 112.8853 "
    "202.0786 110.0758 C201.9663 108.8397 201.9101 108.2216 201.9101 108.2216 C201.6853 105.1873 202.2472 102.2093 "
    "203.5958 99.2874 C205.3938 95.6912 207.4729 92.7132 209.8328 90.3532 C216.8952 83.5524 223.1695 80.8279 227.7012 "
    "81.419 C228.7126 81.6438 229.2183 81.7562 229.2183 81.7562 C231.2411 82.3181 232.983 83.4981 234.444 85.2961 "
    "C236.1297 87.5437 236.9725 89.8475 236.9725 92.2075 C236.8601 94.7922 236.3544 97.096 235.4554 99.1188 C234.444 "
    "101.1417 233.264 102.7712 231.9154 104.0073 C231.1288 104.9064 230.3983 105.6368 229.724 106.1987 C228.3755 "
    "107.4349 226.9426 107.7721 225.4255 107.2102 C223.9084 106.6483 223.0374 105.6368 222.8127 104.1759 C222.5879 "
    "102.715 223.0936 101.3664 224.3298 100.1302 Z",

    "M236.9725 134.5184 C237.0849 134.0689 237.3658 133.1137 237.8154 131.6527 C238.1525 130.9785 238.883 129.0118 "
    "240.0068 125.7528 C241.2429 122.4938 242.4229 119.2348 243.5467 115.9758 C244.7829 112.9415 246.581 108.6711 "
    "248.9409 103.1645 C251.4133 97.4331 253.6047 92.2075 255.5151 87.4875 C255.9647 86.4761 257.0042 84.0038 "
    "258.6337 80.0705 C260.2632 76.1372 261.5275 73.1029 262.4265 70.9677 C264.3369 66.5849 266.5283 61.3593 269.0007 "
    "55.2908 C270.3493 52.1441 272.2597 47.5928 274.7321 41.6367 C276.3054 37.9281 277.8225 34.1634 279.2834 30.3425 "
    "C281.6434 24.6111 282.8796 21.6893 282.992 21.5769 C283.3291 20.6779 283.6662 19.8912 284.0034 19.2169 C284.6777 "
    "17.5312 285.7734 16.576 287.2905 16.3512 C288.8076 16.1265 290.0719 16.6322 291.0833 17.8684 C292.0947 19.1045 "
    "292.2071 20.5655 291.4204 22.2512 C291.0833 23.2626 290.7462 24.0492 290.409 24.6111 C289.7347 26.4092 288.9481 "
    "28.4039 288.049 30.7639 C287.5995 31.9439 287.2062 32.871 286.8691 33.5453 C285.4081 37.2538 283.891 41.0186 "
    "282.3177 44.8395 C279.733 50.7956 277.8225 55.2908 276.5863 58.325 C274.114 64.5059 271.9226 69.7877 270.0121 "
    "74.1706 C269.1131 76.3058 267.8488 79.34 266.2193 83.2733 C264.5898 87.2066 263.5503 89.6228 263.1008 90.5218 "
    "C261.0779 95.3541 258.8865 100.636 256.5266 106.3673 C254.1666 111.7615 252.4247 115.9758 251.3009 119.01 "
    "C250.0647 122.0443 248.8847 125.2471 247.7609 128.6185 C246.6372 131.6527 245.9067 133.6194 245.5695 134.5184 "
    "C245.2324 135.4174 245.0638 135.9793 245.0638 136.2041 C244.6143 138.0022 243.6591 139.126 242.1982 139.5755 "
    "C240.7372 140.025 239.4168 139.7441 238.2368 138.7326 C237.0568 137.7212 236.6354 136.3165 236.9725 134.5184 Z",

    "M269.8435 110.413 C269.8435 110.1882 269.7312 109.8511 269.5064 109.4016 C269.394 109.1768 269.3378 109.0082 "
    "269.3378 108.8959 C270.0121 109.1206 271.0797 109.1206 272.5407 108.8959 C274.4511 108.5587 276.6987 107.5473 "
    "279.2834 105.8616 C281.531 104.2883 283.3853 102.4902 284.8462 100.4674 C285.8576 98.8941 286.4195 97.4893 "
    "286.5319 96.2531 C286.5319 95.2623 285.3119 94.9046 283.6662 94.9046 C281.2573 95.1236 278.345 96.9866 275.5749 "
    "101.1417 C274.5635 102.8274 273.7206 105.1311 273.0464 108.053 C272.5968 110.3006 272.5968 112.3796 273.0464 "
    "114.2901 C273.3835 115.6386 274.3949 116.8186 276.0806 117.83 C279.1717 119.5964 285.0586 119.2526 295.129 "
    "115.1329 C298.0508 113.7844 302.2089 111.7053 307.6031 108.8959 C309.5136 107.8844 312.6602 106.1426 317.043 "
    "103.6702 C318.2792 103.1083 319.7963 102.2655 321.5944 101.1417 C323.1677 100.2426 324.6286 100.2145 325.9772 "
    "101.0574 C327.3257 101.9002 328 103.0521 328 104.5131 C328 105.974 327.2133 107.2102 325.64 108.2216 C323.7296 "
    "109.3454 322.1563 110.2444 320.9201 110.9187 C316.5373 113.2787 313.3906 115.0205 311.4802 116.1443 C305.8612 "
    "119.0662 301.4222 121.2576 298.1632 122.7185 C292.4318 125.0785 287.6557 126.4833 283.8348 126.9328 C283.8348 "
    "126.9328 283.5258 126.9328 282.9077 126.9328 C282.2896 126.9328 281.812 126.989 281.4748 127.1014 C277.7663 "
    "127.1014 274.4511 126.3147 271.5292 124.7414 C270.5178 123.9547 270.0121 123.5614 270.0121 123.5614 C267.5398 "
    "121.6509 265.8541 119.1786 264.955 116.1443 C264.955 115.6948 264.7865 115.2172 264.7865 114.8801 C264.7865 "
    "114.7115 264.7303 114.5148 264.6179 114.2901 C264.2808 111.9301 264.4493 109.1768 265.1236 106.0302 C266.135 "
    "102.2093 267.315 99.1188 268.6636 96.7589 C270.6864 93.6122 272.8216 91.2523 275.0692 89.6789 C278.1034 87.8809 "
    "280.9691 86.9256 283.6662 86.8133 C286.9252 86.8133 289.5662 87.6561 291.589 89.3418 C291.589 89.3418 292.2071 "
    "90.1285 292.4318 90.3532 C294.0052 92.1513 294.7356 94.3427 294.6233 96.9274 C294.2861 99.9617 293.2747 102.7712 "
    "291.589 105.3559 C289.3414 108.3901 286.7567 110.8625 283.8348 112.773 C280.0139 115.1329 276.5863 116.5377 "
    "273.5521 116.9872 C270.0683 117.4367 267.315 117.0996 265.2922 115.9758 C263.157 114.7396 261.9208 113.1663 "
    "261.5836 111.2558 C261.4713 109.3454 262.0613 107.9687 263.3536 107.1259 C264.646 106.283 265.9945 106.1706 "
    "267.3993 106.7887 C268.804 107.4068 269.6188 108.6149 269.8435 110.413 Z",
};

constexpr ColorRgba rgba8(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) noexcept {
    return ColorRgba{static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f, a};
}

void skipSvgSeparators(std::string_view d, size_t& pos) noexcept {
    while (pos < d.size()) {
        const char ch = d[pos];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == ',') {
            ++pos;
        } else {
            break;
        }
    }
}

bool readSvgFloat(std::string_view d, size_t& pos, float& out) noexcept {
    skipSvgSeparators(d, pos);
    if (pos >= d.size()) return false;
    const size_t start = pos;
    if (d[pos] == '+' || d[pos] == '-') ++pos;
    bool hasDigit = false;
    while (pos < d.size() && d[pos] >= '0' && d[pos] <= '9') {
        hasDigit = true;
        ++pos;
    }
    if (pos < d.size() && d[pos] == '.') {
        ++pos;
        while (pos < d.size() && d[pos] >= '0' && d[pos] <= '9') {
            hasDigit = true;
            ++pos;
        }
    }
    if (!hasDigit) {
        pos = start;
        return false;
    }
    if (pos < d.size() && (d[pos] == 'e' || d[pos] == 'E')) {
        size_t expPos = pos + 1;
        if (expPos < d.size() && (d[expPos] == '+' || d[expPos] == '-')) ++expPos;
        bool expDigit = false;
        while (expPos < d.size() && d[expPos] >= '0' && d[expPos] <= '9') {
            expDigit = true;
            ++expPos;
        }
        if (expDigit) pos = expPos;
    }
    std::string token(d.substr(start, pos - start));
    char* endPtr = nullptr;
    const float val = std::strtof(token.c_str(), &endPtr);
    if (endPtr == token.c_str() || !std::isfinite(val)) {
        pos = start;
        return false;
    }
    out = val;
    return true;
}

struct Edge2D {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    int dir = 1; // +1 downward (y0 < y1), -1 upward (y1 < y0)
};

void pushEdge(std::vector<Edge2D>& edges, float x0, float y0, float x1, float y1) {
    if (std::abs(y1 - y0) < 1e-5f) return;
    if (y0 < y1) {
        edges.push_back(Edge2D{x0, y0, x1, y1, +1});
    } else {
        edges.push_back(Edge2D{x1, y1, x0, y0, -1});
    }
}

void flattenCubic(std::vector<Edge2D>& edges, float x0, float y0, float x1, float y1, float x2, float y2, float x3,
                  float y3, int depth = 0) {
    // Flatness check: max distance of control points from chord
    const float dx = x3 - x0;
    const float dy = y3 - y0;
    const float d1 = std::abs((x1 - x3) * dy - (y1 - y3) * dx);
    const float d2 = std::abs((x2 - x3) * dy - (y2 - y3) * dx);
    const float chordSq = dx * dx + dy * dy;
    const float tol = 0.25f;
    if (depth >= 7 || (d1 + d2) * (d1 + d2) <= tol * tol * std::max(chordSq, 1.0f)) {
        pushEdge(edges, x0, y0, x3, y3);
        return;
    }
    const float x01 = 0.5f * (x0 + x1);
    const float y01 = 0.5f * (y0 + y1);
    const float x12 = 0.5f * (x1 + x2);
    const float y12 = 0.5f * (y1 + y2);
    const float x23 = 0.5f * (x2 + x3);
    const float y23 = 0.5f * (y2 + y3);
    const float x012 = 0.5f * (x01 + x12);
    const float y012 = 0.5f * (y01 + y12);
    const float x123 = 0.5f * (x12 + x23);
    const float y123 = 0.5f * (y12 + y23);
    const float x0123 = 0.5f * (x012 + x123);
    const float y0123 = 0.5f * (y012 + y123);
    flattenCubic(edges, x0, y0, x01, y01, x012, y012, x0123, y0123, depth + 1);
    flattenCubic(edges, x0123, y0123, x123, y123, x23, y23, x3, y3, depth + 1);
}

// Lightweight JSON helpers (consistent with a11y_policy.cpp, zero external deps)
size_t skipWs(std::string_view json, size_t pos) noexcept {
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) {
        ++pos;
    }
    return pos;
}

std::optional<size_t> findJsonValueStart(std::string_view json, std::string_view key) noexcept {
    std::string pattern;
    pattern.reserve(key.size() + 2);
    pattern.push_back('"');
    pattern.append(key);
    pattern.push_back('"');

    size_t searchPos = 0;
    while (searchPos < json.size()) {
        const size_t found = json.find(pattern, searchPos);
        if (found == std::string_view::npos) return std::nullopt;
        const size_t afterKey = skipWs(json, found + pattern.size());
        if (afterKey < json.size() && json[afterKey] == ':') {
            return skipWs(json, afterKey + 1);
        }
        searchPos = found + pattern.size();
    }
    return std::nullopt;
}

std::optional<bool> parseJsonBool(std::string_view json, std::string_view key) noexcept {
    const auto pos = findJsonValueStart(json, key);
    if (!pos) return std::nullopt;
    const std::string_view tail = json.substr(*pos);
    if (tail.starts_with("true")) return true;
    if (tail.starts_with("false")) return false;
    return std::nullopt;
}

std::optional<std::string> parseJsonString(std::string_view json, std::string_view key) noexcept {
    const auto pos = findJsonValueStart(json, key);
    if (!pos || *pos >= json.size() || json[*pos] != '"') return std::nullopt;
    size_t i = *pos + 1;
    std::string out;
    while (i < json.size()) {
        const char ch = json[i++];
        if (ch == '\\' && i < json.size()) {
            out.push_back(json[i++]);
            continue;
        }
        if (ch == '"') return out;
        out.push_back(ch);
    }
    return std::nullopt;
}

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

std::optional<ThemeMode> parseThemeMode(std::string_view raw) {
    const std::string lower = toLowerAscii(raw);
    if (lower == "auto" || lower == "system") return ThemeMode::Auto;
    if (lower == "dark") return ThemeMode::Dark;
    if (lower == "light") return ThemeMode::Light;
    if (lower == "accent" || lower == "solid" || lower == "solidaccent") return ThemeMode::Accent;
    return std::nullopt;
}

std::optional<LockStyle> parseLockStyle(std::string_view raw) {
    const std::string lower = toLowerAscii(raw);
    if (lower == "block" || lower == "square") return LockStyle::Block;
    if (lower == "glyph" || lower == "char" || lower == "character") return LockStyle::Glyph;
    return std::nullopt;
}

std::optional<AccentPreset> parseAccentPreset(std::string_view raw) {
    const std::string lower = toLowerAscii(raw);
    if (lower == "blue" || lower == "electricblue" || lower == "#0066ff") return AccentPreset::ElectricBlue;
    if (lower == "orange" || lower == "signalorange" || lower == "#ea580c") return AccentPreset::SignalOrange;
    if (lower == "green" || lower == "mossgreen" || lower == "#16a34a") return AccentPreset::MossGreen;
    return std::nullopt;
}

template <typename SampleFn> std::vector<CellMeta> buildCellGridImpl(const GridMetrics& grid, SampleFn&& sampleInside) {
    std::vector<CellMeta> cells;
    if (grid.cols <= 0 || grid.rows <= 0 || grid.width <= 0.0f) return cells;
    cells.reserve(static_cast<size_t>(grid.cols) * static_cast<size_t>(grid.rows));
    const double invWidth = 1.0 / static_cast<double>(grid.width);

    for (int r = 0; r < grid.rows; ++r) {
        const float cy = grid.offsetY + (static_cast<float>(r) + 0.5f) * grid.cell;
        for (int c = 0; c < grid.cols; ++c) {
            const float cx = grid.offsetX + (static_cast<float>(c) + 0.5f) * grid.cell;
            const double seed = hashCell(c, r);
            const double nx = static_cast<double>(cx) * invWidth;
            const double threshold = nx * 0.72 + seed * 0.28;
            const int bgIdx = std::clamp(static_cast<int>(std::floor(seed * 8.0)), 0, 7);
            const uint8_t lockedIdx = (seed > 0.72) ? uint8_t{5} : (seed > 0.35 ? uint8_t{4} : uint8_t{8});
            const bool inside = sampleInside(cx, cy);

            cells.push_back(CellMeta{
                .col = c,
                .row = r,
                .cx = cx,
                .cy = cy,
                .seed = seed,
                .revealThreshold = threshold,
                .bgGlyphIdx = kBgGlyphIndices[static_cast<size_t>(bgIdx)],
                .lockedGlyphIdx = lockedIdx,
                .inside = inside ? uint8_t{1} : uint8_t{0},
            });
        }
    }
    return cells;
}

} // namespace

const std::array<std::string_view, kWordmarkPathCount>& wordmarkSvgPaths() noexcept {
    return kVerbatimPaths;
}

double hashCell(int col, int row) noexcept {
    const double x = std::sin(static_cast<double>(col) * 127.1 + static_cast<double>(row) * 311.7) * 43758.5453123;
    return x - std::floor(x);
}

double clamp01(double value) noexcept {
    if (!std::isfinite(value)) return 0.0;
    return std::clamp(value, 0.0, 1.0);
}

double easeInOutCubic(double x) noexcept {
    const double v = clamp01(x);
    if (v < 0.5) return 4.0 * v * v * v;
    const double u = -2.0 * v + 2.0;
    return 1.0 - (u * u * u) * 0.5;
}

TargetRect computeTargetRect(float width, float height) noexcept {
    const float safeW = std::max(1.0f, width);
    const float safeH = std::max(1.0f, height);
    const float aspect = kWordmarkViewBox.w / kWordmarkViewBox.h;

    // Matches dotisle (1).html exactly on compact/stage viewports (<= 900 DIP: cap at 460 DIP),
    // and scales proportionally on large fullscreen desktop monitors up to 820 DIP.
    const float maxCapW = (safeW <= 900.0f) ? 460.0f : std::min(safeW * 0.46f, 820.0f);
    float drawW = std::min(safeW * 0.62f, maxCapW);
    float drawH = drawW / aspect;
    const float maxH = safeH * 0.66f;
    if (drawH > maxH) {
        drawH = maxH;
        drawW = drawH * aspect;
    }
    const float scale = drawW / kWordmarkViewBox.w;
    const float x = (safeW - drawW) * 0.5f;
    const float y = (safeH - drawH) * 0.5f;
    return TargetRect{
        .x = x,
        .y = y,
        .w = drawW,
        .h = drawH,
        .scale = scale,
        .tx = x - kWordmarkViewBox.x * scale,
        .ty = y - kWordmarkViewBox.y * scale,
    };
}

OverlayRectPx computeCompactOverlayRect(const MonitorBoundsPx& workArea, uint32_t dpi) noexcept {
    constexpr float kOverlayDipWidth = 420.0f;
    constexpr float kOverlayDipHeight = 148.0f;
    constexpr float kOverlayTopMarginDip = 56.0f;

    const int workW = std::max(1, workArea.right - workArea.left);
    const int workH = std::max(1, workArea.bottom - workArea.top);
    const float scale = static_cast<float>(dpi >= 96u ? dpi : 96u) / 96.0f;

    const int desiredW = std::max(1, static_cast<int>(std::lround(kOverlayDipWidth * scale)));
    const int desiredH = std::max(1, static_cast<int>(std::lround(kOverlayDipHeight * scale)));
    // Strictly cap relative to work area so the overlay can never cover the full screen.
    const int maxW = std::max(1, workW / 2);
    const int maxH = std::max(1, workH / 4);
    const int width = std::min(desiredW, maxW);
    const int height = std::min(desiredH, maxH);

    const int left = workArea.left + (workW - width) / 2;
    const int topOffset = static_cast<int>(std::lround(kOverlayTopMarginDip * scale));
    const int maxTop = std::max(workArea.top, workArea.bottom - height);
    const int top = std::clamp(workArea.top + topOffset, workArea.top, maxTop);

    return OverlayRectPx{
        .left = left,
        .top = top,
        .width = width,
        .height = height,
    };
}

GridMetrics computeGridMetrics(float width, float height) noexcept {
    const float safeW = std::max(1.0f, width);
    const float safeH = std::max(1.0f, height);
    float cell = 6.0f;
    if (safeW < 520.0f) {
        cell = 5.0f;
    } else if (safeW > 1200.0f) {
        cell = std::clamp(std::round(safeW / 200.0f), 6.0f, 10.0f);
    }
    const int cols = std::max(1, static_cast<int>(std::floor(safeW / cell)));
    const int rows = std::max(1, static_cast<int>(std::floor(safeH / cell)));
    const float offsetX = (safeW - static_cast<float>(cols) * cell) * 0.5f;
    const float offsetY = (safeH - static_cast<float>(rows) * cell) * 0.5f;
    const float fontSize = std::max(5.0f, std::round(cell * 0.92f));
    const float blockPad = std::max(0.7f, cell * 0.14f);
    return GridMetrics{
        .width = safeW,
        .height = safeH,
        .cell = cell,
        .cols = cols,
        .rows = rows,
        .offsetX = offsetX,
        .offsetY = offsetY,
        .fontSize = fontSize,
        .blockPad = blockPad,
    };
}

TimelineState evaluateTimeline(double normalizedT) noexcept {
    const double t = clamp01(normalizedT);
    const double lockStep = clamp01(t / 0.40);
    const double morphRaw = clamp01((t - 0.53) / 0.21);
    const double morph = easeInOutCubic(morphRaw);
    const double exitStep = clamp01((t - 0.84) / 0.16);
    const double globalAlpha = 1.0 - exitStep;

    Phase phase = Phase::Decode;
    if (t >= 1.0) {
        phase = Phase::Finished;
    } else if (t >= 0.84) {
        phase = Phase::FadeOut;
    } else if (t >= 0.74) {
        phase = Phase::VectorHold;
    } else if (t >= 0.53) {
        phase = Phase::Morph;
    } else if (t >= 0.40) {
        phase = Phase::GlyphHold;
    }

    return TimelineState{
        .t = t,
        .phase = phase,
        .lockStep = lockStep,
        .morph = morph,
        .exitStep = exitStep,
        .globalAlpha = static_cast<float>(globalAlpha),
        .glyphAlpha = static_cast<float>((1.0 - morph) * globalAlpha),
        .vectorAlpha = static_cast<float>(morph * globalAlpha),
        .finished = t >= 1.0,
    };
}

CellRenderOp evaluateCell(const CellMeta& cell, const TimelineState& timeline, LockStyle style) noexcept {
    const bool isLocked = timeline.lockStep >= cell.revealThreshold;
    const bool isScrambling = !isLocked && timeline.lockStep > (cell.revealThreshold - 0.18);

    if (cell.inside != 0 && isLocked) {
        if (style == LockStyle::Block) {
            return CellRenderOp{
                .drawBlock = true,
                .glyphIdx = 0,
                .color = CellColorSlot::Logo,
            };
        }
        return CellRenderOp{
            .drawBlock = false,
            .glyphIdx = cell.lockedGlyphIdx,
            .color = CellColorSlot::Logo,
        };
    }

    if (isScrambling) {
        const int frameBucket = static_cast<int>(std::floor(timeline.t * 28.0 + cell.seed * 10.0));
        const int rawIdx = frameBucket + cell.col + cell.row;
        const int wrapped = ((rawIdx % 7) + 7) % 7;
        return CellRenderOp{
            .drawBlock = false,
            .glyphIdx = kScrambleGlyphIndices[static_cast<size_t>(wrapped)],
            .color = cell.inside != 0 ? CellColorSlot::ScrambleHighlight : CellColorSlot::BgGlyph,
        };
    }

    return CellRenderOp{
        .drawBlock = false,
        .glyphIdx = cell.bgGlyphIdx,
        .color = CellColorSlot::BgGlyph,
    };
}

PaletteTokens resolvePalette(ThemeMode mode, AccentPreset accent, bool systemDark) noexcept {
    ThemeMode resolved = mode;
    if (resolved == ThemeMode::Auto) {
        resolved = systemDark ? ThemeMode::Dark : ThemeMode::Light;
    }

    ColorRgba accentColor = rgba8(0x00, 0x66, 0xFF, 1.0f);
    ColorRgba accentBgInk = rgba8(10, 32, 92, 0.52f);
    switch (accent) {
    case AccentPreset::ElectricBlue:
        accentColor = rgba8(0x00, 0x66, 0xFF, 1.0f);
        accentBgInk = rgba8(10, 32, 92, 0.52f);
        break;
    case AccentPreset::SignalOrange:
        accentColor = rgba8(0xEA, 0x58, 0x0C, 1.0f);
        accentBgInk = rgba8(92, 28, 6, 0.48f);
        break;
    case AccentPreset::MossGreen:
        accentColor = rgba8(0x16, 0xA3, 0x4A, 1.0f);
        accentBgInk = rgba8(8, 66, 30, 0.48f);
        break;
    }

    if (resolved == ThemeMode::Light) {
        return PaletteTokens{
            .resolvedTheme = ThemeMode::Light,
            .bg = rgba8(0xF4, 0xF5, 0xF7, 1.0f),
            .bgGlyph = rgba8(15, 23, 42, 0.20f),
            .logo = rgba8(0x19, 0x19, 0x19, 1.0f),
            .accent = accentColor,
            .scrambleHighlight = accentColor,
        };
    }

    if (resolved == ThemeMode::Accent) {
        return PaletteTokens{
            .resolvedTheme = ThemeMode::Accent,
            .bg = accentColor,
            .bgGlyph = accentBgInk,
            .logo = rgba8(0xFF, 0xFF, 0xFF, 1.0f),
            .accent = accentColor,
            .scrambleHighlight = rgba8(0xFF, 0xFF, 0xFF, 1.0f),
        };
    }

    return PaletteTokens{
        .resolvedTheme = ThemeMode::Dark,
        .bg = rgba8(0x11, 0x12, 0x14, 1.0f),
        .bgGlyph = rgba8(243, 244, 246, 0.22f),
        .logo = rgba8(0xF7, 0xF7, 0xF8, 1.0f),
        .accent = accentColor,
        .scrambleHighlight = accentColor,
    };
}

ParsedPath parseSvgPath(std::string_view d) {
    ParsedPath result;
    size_t pos = 0;
    char cmd = 0;
    float curX = 0.0f;
    float curY = 0.0f;
    SubPath* active = nullptr;

    while (pos < d.size()) {
        skipSvgSeparators(d, pos);
        if (pos >= d.size()) break;

        const char ch = d[pos];
        if (std::isalpha(static_cast<unsigned char>(ch))) {
            cmd = ch;
            ++pos;
            if (cmd == 'Z' || cmd == 'z') {
                if (active) {
                    active->closed = true;
                    curX = active->startX;
                    curY = active->startY;
                    active = nullptr;
                }
                continue;
            }
        }

        if (cmd == 'M' || cmd == 'm') {
            float x = 0.0f, y = 0.0f;
            if (!readSvgFloat(d, pos, x) || !readSvgFloat(d, pos, y)) break;
            if (cmd == 'm') {
                x += curX;
                y += curY;
            }
            result.subpaths.push_back(SubPath{.startX = x, .startY = y, .segments = {}, .closed = false});
            active = &result.subpaths.back();
            curX = x;
            curY = y;
            cmd = (cmd == 'M') ? 'L' : 'l';
        } else if (cmd == 'L' || cmd == 'l') {
            float x = 0.0f, y = 0.0f;
            if (!readSvgFloat(d, pos, x) || !readSvgFloat(d, pos, y)) break;
            if (cmd == 'l') {
                x += curX;
                y += curY;
            }
            if (!active) {
                result.subpaths.push_back(SubPath{.startX = curX, .startY = curY, .segments = {}, .closed = false});
                active = &result.subpaths.back();
            }
            active->segments.push_back(PathSegment{
                .kind = PathSegment::Kind::Line,
                .x1 = x,
                .y1 = y,
                .x2 = x,
                .y2 = y,
                .x3 = x,
                .y3 = y,
            });
            curX = x;
            curY = y;
        } else if (cmd == 'C' || cmd == 'c') {
            float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f, x3 = 0.0f, y3 = 0.0f;
            if (!readSvgFloat(d, pos, x1) || !readSvgFloat(d, pos, y1) || !readSvgFloat(d, pos, x2) ||
                !readSvgFloat(d, pos, y2) || !readSvgFloat(d, pos, x3) || !readSvgFloat(d, pos, y3)) {
                break;
            }
            if (cmd == 'c') {
                x1 += curX;
                y1 += curY;
                x2 += curX;
                y2 += curY;
                x3 += curX;
                y3 += curY;
            }
            if (!active) {
                result.subpaths.push_back(SubPath{.startX = curX, .startY = curY, .segments = {}, .closed = false});
                active = &result.subpaths.back();
            }
            active->segments.push_back(PathSegment{
                .kind = PathSegment::Kind::Cubic,
                .x1 = x1,
                .y1 = y1,
                .x2 = x2,
                .y2 = y2,
                .x3 = x3,
                .y3 = y3,
            });
            curX = x3;
            curY = y3;
        } else {
            break;
        }
    }
    return result;
}

std::vector<ParsedPath> parseWordmarkGeometry() {
    std::vector<ParsedPath> out;
    out.reserve(kWordmarkPathCount);
    for (const auto d : kVerbatimPaths) {
        out.push_back(parseSvgPath(d));
    }
    return out;
}

std::vector<uint8_t> rasterizeWordmarkMask(int maskW, int maskH, const TargetRect& target) {
    if (maskW <= 0 || maskH <= 0) return {};
    std::vector<uint8_t> alpha(static_cast<size_t>(maskW) * static_cast<size_t>(maskH), 0u);
    const auto paths = parseWordmarkGeometry();

    std::vector<Edge2D> edges;
    edges.reserve(4096);

    auto tx = [&](float x) noexcept { return x * target.scale + target.tx; };
    auto ty = [&](float y) noexcept { return y * target.scale + target.ty; };

    for (const auto& p : paths) {
        for (const auto& sp : p.subpaths) {
            float cx = tx(sp.startX);
            float cy = ty(sp.startY);
            const float sx = cx;
            const float sy = cy;
            for (const auto& seg : sp.segments) {
                if (seg.kind == PathSegment::Kind::Line) {
                    const float nx = tx(seg.x3);
                    const float ny = ty(seg.y3);
                    pushEdge(edges, cx, cy, nx, ny);
                    cx = nx;
                    cy = ny;
                } else {
                    const float x1 = tx(seg.x1);
                    const float y1 = ty(seg.y1);
                    const float x2 = tx(seg.x2);
                    const float y2 = ty(seg.y2);
                    const float x3 = tx(seg.x3);
                    const float y3 = ty(seg.y3);
                    flattenCubic(edges, cx, cy, x1, y1, x2, y2, x3, y3);
                    cx = x3;
                    cy = y3;
                }
            }
            if (sp.closed) {
                pushEdge(edges, cx, cy, sx, sy);
            }
        }
    }

    if (edges.empty()) return alpha;

    // 4x vertical sub-scanline supersampling with nonzero winding rule
    constexpr int kSubSamples = 4;
    struct Crossing {
        float x;
        int dir;
    };
    std::vector<Crossing> crossings;
    crossings.reserve(64);
    std::vector<uint16_t> rowAccum(static_cast<size_t>(maskW), 0u);

    for (int y = 0; y < maskH; ++y) {
        std::fill(rowAccum.begin(), rowAccum.end(), uint16_t{0});
        for (int s = 0; s < kSubSamples; ++s) {
            const float sy = static_cast<float>(y) + (static_cast<float>(s) + 0.5f) / static_cast<float>(kSubSamples);
            crossings.clear();
            for (const auto& e : edges) {
                if (sy >= e.y0 && sy < e.y1) {
                    const float t = (sy - e.y0) / (e.y1 - e.y0);
                    const float ix = e.x0 + t * (e.x1 - e.x0);
                    crossings.push_back(Crossing{ix, e.dir});
                }
            }
            if (crossings.empty()) continue;
            std::sort(crossings.begin(), crossings.end(),
                      [](const Crossing& a, const Crossing& b) { return a.x < b.x; });

            int winding = 0;
            size_t i = 0;
            while (i < crossings.size()) {
                const float spanStart = crossings[i].x;
                winding += crossings[i].dir;
                ++i;
                while (i < crossings.size() && winding != 0) {
                    const float spanEnd = crossings[i].x;
                    winding += crossings[i].dir;
                    ++i;
                    if (winding == 0) {
                        const int x0 = std::max(0, static_cast<int>(std::floor(spanStart)));
                        const int x1 = std::min(maskW - 1, static_cast<int>(std::floor(spanEnd)));
                        for (int x = x0; x <= x1; ++x) {
                            const float left = std::max(spanStart, static_cast<float>(x));
                            const float right = std::min(spanEnd, static_cast<float>(x + 1));
                            if (right > left) {
                                rowAccum[static_cast<size_t>(x)] =
                                    static_cast<uint16_t>(rowAccum[static_cast<size_t>(x)] +
                                                          static_cast<uint16_t>(std::round((right - left) * 255.0f)));
                            }
                        }
                        break;
                    }
                }
            }
        }
        uint8_t* dstRow = alpha.data() + static_cast<size_t>(y) * static_cast<size_t>(maskW);
        for (int x = 0; x < maskW; ++x) {
            const uint32_t avg = (static_cast<uint32_t>(rowAccum[static_cast<size_t>(x)]) + 2u) / 4u;
            dstRow[x] = static_cast<uint8_t>(std::min<uint32_t>(255u, avg));
        }
    }

    return alpha;
}

bool sampleMask5PointAlpha(const uint8_t* alphaMask, int maskW, int maskH, float cx, float cy, float cell) noexcept {
    if (!alphaMask || maskW <= 0 || maskH <= 0) return false;
    auto sample = [&](float px, float py) noexcept -> int {
        const int x = std::clamp(static_cast<int>(std::lround(px)), 0, maskW - 1);
        const int y = std::clamp(static_cast<int>(std::lround(py)), 0, maskH - 1);
        return static_cast<int>(
            alphaMask[static_cast<size_t>(y) * static_cast<size_t>(maskW) + static_cast<size_t>(x)]);
    };
    const float d = cell * 0.28f;
    const int sum = sample(cx, cy) + sample(cx - d, cy - d) + sample(cx + d, cy - d) + sample(cx - d, cy + d) +
                    sample(cx + d, cy + d);
    return (static_cast<float>(sum) / (5.0f * 255.0f)) > 0.32f;
}

bool sampleMask5PointBgra(const uint8_t* bgraMask, int maskW, int maskH, int strideBytes, float cx, float cy,
                          float cell) noexcept {
    if (!bgraMask || maskW <= 0 || maskH <= 0 || strideBytes < maskW * 4) return false;
    auto sample = [&](float px, float py) noexcept -> int {
        const int x = std::clamp(static_cast<int>(std::lround(px)), 0, maskW - 1);
        const int y = std::clamp(static_cast<int>(std::lround(py)), 0, maskH - 1);
        const uint8_t* row = bgraMask + static_cast<size_t>(y) * static_cast<size_t>(strideBytes);
        return static_cast<int>(row[static_cast<size_t>(x) * 4u + 3u]);
    };
    const float d = cell * 0.28f;
    const int sum = sample(cx, cy) + sample(cx - d, cy - d) + sample(cx + d, cy - d) + sample(cx - d, cy + d) +
                    sample(cx + d, cy + d);
    return (static_cast<float>(sum) / (5.0f * 255.0f)) > 0.32f;
}

std::vector<CellMeta> buildCellGridFromAlphaMask(const GridMetrics& grid, const uint8_t* alphaMask, int maskW,
                                                 int maskH) {
    return buildCellGridImpl(grid, [&](float cx, float cy) noexcept {
        return sampleMask5PointAlpha(alphaMask, maskW, maskH, cx, cy, grid.cell);
    });
}

std::vector<CellMeta> buildCellGridFromBgraMask(const GridMetrics& grid, const uint8_t* bgraMask, int maskW, int maskH,
                                                int strideBytes) {
    return buildCellGridImpl(grid, [&](float cx, float cy) noexcept {
        return sampleMask5PointBgra(bgraMask, maskW, maskH, strideBytes, cx, cy, grid.cell);
    });
}

StartupSignatureConfig parseStartupConfigJson(std::string_view json) noexcept {
    StartupSignatureConfig cfg{};
    // Support both StartupAnimationEnabled (new spec) and StartupSignatureEnabled (existing DotIsle setting)
    if (auto animEnabled = parseJsonBool(json, "StartupAnimationEnabled")) {
        cfg.enabled = *animEnabled;
    } else if (auto sigEnabled = parseJsonBool(json, "StartupSignatureEnabled")) {
        cfg.enabled = *sigEnabled;
    }

    if (auto anim = parseJsonBool(json, "Animation")) {
        cfg.animationEnabled = *anim;
    }
    if (auto reduce = parseJsonBool(json, "ReduceMotionEnabled")) {
        cfg.reduceMotionEnabled = *reduce;
    }
    if (auto pReduce = parseJsonBool(json, "reduced_motion")) {
        cfg.persistentReducedMotion = *pReduce;
    }

    if (auto sigTheme = parseJsonString(json, "StartupSignatureTheme")) {
        if (auto parsed = parseThemeMode(*sigTheme)) cfg.themeMode = *parsed;
    } else if (auto animTheme = parseJsonString(json, "StartupAnimationTheme")) {
        if (auto parsed = parseThemeMode(*animTheme)) cfg.themeMode = *parsed;
    } else if (auto settingsTheme = parseJsonString(json, "SettingsTheme")) {
        if (auto parsed = parseThemeMode(*settingsTheme)) cfg.themeMode = *parsed;
    }

    if (auto sigStyle = parseJsonString(json, "StartupSignatureStyle")) {
        if (auto parsed = parseLockStyle(*sigStyle)) cfg.lockStyle = *parsed;
    } else if (auto animStyle = parseJsonString(json, "StartupAnimationStyle")) {
        if (auto parsed = parseLockStyle(*animStyle)) cfg.lockStyle = *parsed;
    }

    if (auto sigAccent = parseJsonString(json, "StartupSignatureAccent")) {
        if (auto parsed = parseAccentPreset(*sigAccent)) cfg.accentPreset = *parsed;
    } else if (auto animAccent = parseJsonString(json, "StartupAnimationAccent")) {
        if (auto parsed = parseAccentPreset(*animAccent)) cfg.accentPreset = *parsed;
    }

    return cfg;
}

bool isStartupMotionAllowed(const StartupSignatureConfig& config) noexcept {
    return a11y::isAppMotionAllowed(config.animationEnabled, config.reduceMotionEnabled,
                                    config.persistentReducedMotion);
}

bool StartupSignatureController::shouldTrigger(const LaunchContext& launch,
                                               const StartupSignatureConfig& config) const noexcept {
    if (triggeredOnce_) return false;
    if (launch.standalone || launch.isTestPipe || launch.warmLaunch || launch.moduleCheck || launch.skipEnvSet) {
        return false;
    }
    if (!config.enabled) return false;
    return isStartupMotionAllowed(config);
}

bool StartupSignatureController::start(uint64_t nowMs, const LaunchContext& launch,
                                       const StartupSignatureConfig& config) noexcept {
    if (!shouldTrigger(launch, config)) return false;
    triggeredOnce_ = true;
    startMs_ = nowMs;
    state_ = LifecycleState::Playing;
    lastTimeline_ = evaluateTimeline(0.0);
    return true;
}

TimelineState StartupSignatureController::tick(uint64_t nowMs) noexcept {
    if (state_ != LifecycleState::Playing) return lastTimeline_;
    if (nowMs < startMs_) {
        // Guard against unexpected clock rollback so the overlay never stalls indefinitely.
        lastTimeline_ = evaluateTimeline(1.0);
        state_ = LifecycleState::Completed;
        return lastTimeline_;
    }
    const double elapsedMs = static_cast<double>(nowMs - startMs_);
    const double t = elapsedMs / kTotalDurationMs;
    lastTimeline_ = evaluateTimeline(t);
    if (lastTimeline_.finished) {
        state_ = LifecycleState::Completed;
    }
    return lastTimeline_;
}

void StartupSignatureController::skip() noexcept {
    if (state_ == LifecycleState::Playing) {
        state_ = LifecycleState::Skipped;
        lastTimeline_ = evaluateTimeline(1.0);
    }
}

void StartupSignatureController::markDestroyed() noexcept {
    state_ = LifecycleState::Destroyed;
}

} // namespace island::startup
